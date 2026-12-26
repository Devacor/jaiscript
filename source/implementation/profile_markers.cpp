// The script profiler's markers (detail/profile_markers.hpp): profile::scoped, profile::count and the profile::section type
#include <jaiscript/detail/profile_markers.hpp>
#include <jaiscript/detail/profiler.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/core/script_namespace.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/environment.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <memory>
#include <string>

namespace jai::detail {

namespace {
	// a marker's name: a string or a utf8_string where it stands, a string the host bound through a copy
	const std::string* profile_marker_text(const script_value& a_name, std::string& a_copy) {
		if (const std::string* text = a_name.text_bytes()) { return text; }
		if (!a_name.is_string()) { return nullptr; }
		a_copy = a_name.as_string();
		return &a_copy;
	}

	std::shared_ptr<profile_state> profile_marks_of(engine& a_engine) {
		execution_backend* backend = engine_access::calling_backend(a_engine);
		return backend ? backend->profile_marks() : std::shared_ptr<profile_state>();
	}

}

script_value profile_scoped(engine& a_engine, const std::shared_ptr<profile_state>& a_state, std::string_view a_name, const void* a_site) {
	if (a_state) { return script_value::make_profile_section(profile_state::open_section(a_state, a_name, a_site), &a_engine); }
	return engine_access::profile_inert_section(a_engine);
}

script_value profile_scoped(engine& a_engine, std::string_view a_name) {
	const std::shared_ptr<profile_state> state = profile_marks_of(a_engine);
	if (state) { state->marker_called(); }
	return profile_scoped(a_engine, state, a_name, nullptr);
}

void profile_count(engine& a_engine, std::string_view a_name, int64_t a_by) {
	if (const std::shared_ptr<profile_state> state = profile_marks_of(a_engine)) {
		state->marker_called();
		state->count(a_name, a_by);
	}
}

namespace {
	// s.stop() / s.start(): the inert section does nothing, and neither does one its own thread did not open
	checked_result<script_value> profile_section_call(const builtin_method_context& a_ctx, script_value& a_self, const std::vector<script_value>& a_args, bool a_stop) {
		if (!a_args.empty()) { return checked_result<script_value>(make_error_code(runtime_error_code::argument_count_mismatch), a_stop ? "stop() takes no arguments" : "start() takes no arguments"); }
		const script_value& self = a_self.deref();
		if (self.raw_storage_index() != script_value::TYPEID_PROFILE_SECTION) {
			return checked_result<script_value>(make_error_code(runtime_error_code::type_mismatch), a_stop ? "stop() can only be called on profile::section" : "start() can only be called on profile::section");
		}
		if (profile_section_record* record = self.unchecked_profile_section()) {
			record->called();
			if (a_stop) {
				record->stop();
			} else {
				record->start();
			}
		}
		return script_value(std::monostate{}, a_ctx.get_engine());
	}
}

const builtin_method* profile_section_method(const engine& a_engine, uint64_t a_member) {
	const profile_section_methods& methods = engine_access::profile_section_methods(a_engine);
	if (a_member == methods.stop_id) { return &methods.stop; }
	if (a_member == methods.start_id) { return &methods.start; }
	return nullptr;
}

// The arguments are checked whether or not the engine profiles: a marker never changes what its program does
checked_result<script_value> profile_marker_entry::call(const script_value* a_args, size_t a_count) const {
	if (scoped) {
		if (a_count != 1) { return checked_result<script_value>(make_error_code(runtime_error_code::argument_count_mismatch), "profile::scoped expects exactly 1 argument (name)"); }
		std::string copy;
		const std::string* name = profile_marker_text(a_args[0], copy);
		if (!name) { return checked_result<script_value>(make_error_code(runtime_error_code::type_mismatch), "profile::scoped expects a string name"); }
		return profile_scoped(*eng, *name);
	}
	if (a_count == 0 || a_count > 2) { return checked_result<script_value>(make_error_code(runtime_error_code::argument_count_mismatch), "profile::count expects 1 or 2 arguments (name, [n])"); }
	std::string copy;
	const std::string* name = profile_marker_text(a_args[0], copy);
	if (!name) { return checked_result<script_value>(make_error_code(runtime_error_code::type_mismatch), "profile::count expects a string name"); }
	int64_t by = 1;
	if (a_count == 2) {
		const script_value& given = a_args[1].deref();
		if (!given.is_int()) { return checked_result<script_value>(make_error_code(runtime_error_code::type_mismatch), "profile::count expects an int for n"); }
		by = given.as_int();
	}
	profile_count(*eng, *name, by);
	return script_value(std::monostate{}, eng);
}

void register_profile_markers(engine& a_engine) {
	profile_section_methods& methods = engine_access::profile_section_methods(a_engine);
	methods.stop_id = engine_access::symbolize(a_engine, "stop");
	methods.start_id = engine_access::symbolize(a_engine, "start");
	methods.stop = [](const builtin_method_context& a_ctx, script_value& a_self, const std::vector<script_value>& a_args) { return profile_section_call(a_ctx, a_self, a_args, true); };
	methods.start = [](const builtin_method_context& a_ctx, script_value& a_self, const std::vector<script_value>& a_args) { return profile_section_call(a_ctx, a_self, a_args, false); };
	engine_access::profile_inert_section(a_engine, script_value::make_profile_section({}, &a_engine));

	const uint64_t profile_id = engine_access::symbolize(a_engine, "profile");
	auto& space = engine_access::script_namespaces(a_engine)[profile_id];
	if (!space) { space = std::make_shared<script_namespace_data>(); }
	const auto set_marker = [&](uint64_t a_name, bool a_scoped) {
		const script_value marker = script_value::make_function(profile_marker_entry{&a_engine, a_scoped}, &a_engine);
		engine_access::set_namespace_entry(a_engine, profile_id, a_name, marker);
		a_engine.add_host_direct(marker, engine::host_direct_any_arity, [](const void* a_entry, const script_value* a_args, size_t a_count) {
			return static_cast<const profile_marker_entry*>(a_entry)->call(a_args, a_count);
		}, marker.unchecked_as_function().target<profile_marker_entry>());
	};
	const uint64_t scoped = engine_access::symbolize(a_engine, "scoped");
	set_marker(scoped, true);
	host_entry_signature scoped_signature;
	scoped_signature.min_args = 1;
	scoped_signature.max_args = 1;
	scoped_signature.params = {script_value_type::jai_string_type};
	scoped_signature.result = script_value_type::jai_profile_section_type;
	scoped_signature.nodiscard = true;
	space->signatures[scoped] = std::move(scoped_signature);

	// profile::section(): the inert section, what a declaration of the type holds until it is given one
	const uint64_t section = engine_access::symbolize(a_engine, "section");
	engine_access::set_namespace_entry(a_engine, profile_id, section, script_value::make_function([eng = &a_engine](const std::vector<script_value>& a_args) -> checked_result<script_value> {
		if (!a_args.empty()) { return checked_result<script_value>(make_error_code(runtime_error_code::argument_count_mismatch), "profile::section() takes no arguments"); }
		return engine_access::profile_inert_section(*eng);
	}, &a_engine));
	host_entry_signature section_signature;
	section_signature.result = script_value_type::jai_profile_section_type;
	space->signatures[section] = std::move(section_signature);

	const uint64_t count = engine_access::symbolize(a_engine, "count");
	set_marker(count, false);
	host_entry_signature count_signature;
	count_signature.min_args = 1;
	count_signature.max_args = 2;
	count_signature.params = {script_value_type::jai_string_type, script_value_type::jai_int_type};
	space->signatures[count] = std::move(count_signature);
}

} // namespace jai::detail
