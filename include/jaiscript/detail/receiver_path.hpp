#pragma once

#ifndef __JAISCRIPT_DETAIL_RECEIVER_PATH_HPP__
#define __JAISCRIPT_DETAIL_RECEIVER_PATH_HPP__

#include <jaiscript/detail/arg_capture.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/host_member.hpp>
#include <jaiscript/detail/ref_lvalue.hpp>
#include <jaiscript/detail/static_store.hpp>
#include <jaiscript/detail/string_mutator_receiver.hpp>
#include <jaiscript/detail/transient_read.hpp>
#include <algorithm>

namespace jai::detail {

	// A method call's receiver around arguments that may run code: a name, any other value, or members read from one (`a.b.c`, `f().xs`,
	// `h->xs`). `this`, a handle, and what a call or an accessor gave is the one evaluated ahead of them, held while they run; the members after
	// the last of those, or the whole path from its variable where there is none, are read when the call is made. A class value read over a
	// handle or `this` is itself what is held, since an assignment writes it: its owner dies where C++ ends it. One walk for both backends:
	// read(link, owner, out) is a backend's member read, false once it failed or unwinds
	class receiver_path {
	public:
		explicit receiver_path(const expression* receiver, const member_expr* callee = nullptr) :
			receiver_(receiver),
			reset_(callee && callee->member == k_handle_reset_name ? callee : nullptr) {
			if (!transient_read_marker::path_receiver(receiver)) { return; }
			for (; receiver->get_type() == node_type::member_expr && !static_cast<const member_expr*>(receiver)->is_static; receiver = base()) { ++links_; }
		}

		size_t links() const { return links_; }
		const expression* base() const { return links_ == 0 ? receiver_ : link(links_ - 1).object.get(); }
		bool from_variable() const { return transient_read_marker::names_variable(base()); }
		bool found_again() const { return from_variable() || base()->get_type() == node_type::this_expr; }   // `variable` finds its base
		// What the T& names, which a handle held over it does not mind: found by at_call, where any other name is read again
		bool may_be_gone() const { return base()->get_type() == node_type::identifier_expr && static_cast<const identifier_expr*>(base())->binding.reference_declaration; }

		// `value`, the base's, becomes the path's, and `kept` what the call reads it from: an invalid value for the variable, else an array of
		// the held value and the count of the links after it; null where the call takes `value` itself (a handle, the place of one its reset()
		// writes, a null)
		template <class Read>
		bool ahead(script_value& value, script_value& kept, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbols, Read&& read) const {
			const script_value root = value;   // what the path reads from lives to its end
			script_value held(std::monostate{}, eng);
			size_t after = links_;
			bool holds = false;
			auto hold = [&](size_t links) {
				holds = true;
				held = is_handle(value) ? script_value(value.deref()) : value;
				script_value::bind_view(held);   // a T& result follows its element
				after = links;
			};
			if (!from_variable() || is_handle(value)) { hold(after); }
			bool named = found_again(), stays = named && (is_handle(value) || base()->get_type() == node_type::this_expr);
			const auto resets = [&](const script_value& place) { return reset_ && place.is_reference() && handle_reset_applies(place.deref(), reset_->member_id); };
			for (size_t i = links_; i-- > 0;) {
				if (i == 0 && reset_ && link(0).place_read) {
					auto place = evaluated_member_reference(value, &link(0), caller, env, eng, symbols);
					if (place && resets(place.value())) {
						value = std::move(place.value());
						break;
					}
				}
				const bool script_field = reads_script_field(value.deref(), link(i), symbols);
				const bool field = script_field || host_data_member(value.deref(), link(i).member_id, eng);
				const bool one_object = stays && script_field && holds_one_object(value.deref(), link(i).member_id, eng);
				script_value member(std::monostate{}, eng);
				if (!read(link(i), value, member)) { return false; }
				value = std::move(member);
				if (!field || is_handle(value)) { hold(i); }
				named = named && field;
				stays = named && (one_object || is_handle(value));
			}
			if (resets(value)) {
				script_value::bind_view(value);
				return true;
			}
			if (value.is_null()) { return true; }
			if (is_handle(value)) {
				value = std::move(held);
				return true;
			}
			if (stays) { return true; }
			if (!holds) {
				kept = script_value::make_invalid(eng);
				return true;
			}
			kept = holding(std::move(held), after, eng);
			return true;
		}

		// ahead, for a path of a found_again base that was read whole, `value` what it gave: the places on the way are found with no code run, and
		// where an accessor stands among them `value` itself is held. `kept` is what ahead gives: null for a handle
		void keep(const script_value& value, script_value& kept, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbols) const {
			if (value.is_null() || is_handle(value)) { return; }
			script_value at = named_now(caller, env, eng, symbols);
			if (!at.is_null()) {
				at = script_value(at.deref_elements());
				const auto field = [&](const member_expr& link, const script_value& owner, script_value& out) {
					const script_value held = owner.deref();
					if (reads_script_field(held, link, symbols) || host_data_member(held, link.member_id, eng)) { out = member_now(held, link.member_id, eng); }
					return !out.is_null();
				};
				if (ahead(at, kept, caller, env, eng, symbols, field) && waits(kept)) { return; }
			}
			script_value held = value;
			script_value::bind_view(held);
			kept = holding(std::move(held), 0, eng);
		}

		static bool waits(const script_value& kept) {
			return kept.is_invalid() || (kept.raw_storage_index() == script_value::TYPEID_ARRAY && kept.type_info_raw() && kept.type_info_raw()->base_type == script_value_type::jai_invalid_type);
		}

		// A value read whole that no keep went over, and the call takes as it is: an object, a function or a container, and where `text_moves` is not set (a text
		// is found again, whose place a mutator writes) any other value itself
		static bool stands(const script_value& value, bool text_moves) {
			switch (value.raw_storage_index()) {
			case script_value::TYPEID_OBJECT: case script_value::TYPEID_MAP: case script_value::TYPEID_FUNCTION: return true;
			case script_value::TYPEID_ARRAY: case script_value::TYPEID_INVALID: return !waits(value);
			default: return !text_moves && !capture_candidate(value, transient_read_marker::arg_capture_full);
			}
		}

		// `value`, the base's now (null: found here), becomes what the call is made on, or the reference that names nothing any more. A string's is
		// its place, which a mutator writes
		template <class Read>
		bool at_call(const script_value& kept, script_value& value, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbols, Read&& read) const {
			size_t links = links_;
			if (kept.raw_storage_index() == script_value::TYPEID_ARRAY) {
				links = take_held(kept, value);
			} else if (value.is_null()) {
				value = named_now(caller, env, eng, symbols);
				if (!gone_reference_text(value)) { value = script_value(value.deref_elements()); }
			}
			while (links-- > 0 && !gone_reference_text(value)) {
				script_value owner = std::move(value);
				value = script_value(std::monostate{}, eng);
				if (!read(link(links), owner, value)) { return false; }
				if (links != 0 || symbols->frozen() || !(value.is_string() || value.is_utf8_string())) { continue; }
				owner = script_value(owner.deref());
				auto place = ref_member_step(owner, &link(0), true, caller, env, eng, symbols, [](script_value ref) -> checked_result<script_value> { return ref; }, class_definition::k_user_getter);
				if (place && *place) { value = std::move(place->value()); }
			}
			return true;
		}

		// What the receiver is while the arguments run, found with no code run (null where that takes some): how its method binds one of them
		script_value now(const script_value& kept, const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbols) const {
			script_value value(std::monostate{}, eng);
			size_t links = links_;
			if (kept.raw_storage_index() == script_value::TYPEID_ARRAY) { links = take_held(kept, value); } else { value = named_now(caller, env, eng, symbols); }
			while (links-- > 0 && !gone_reference_text(value)) {
				const script_value owner = std::exchange(value, script_value(std::monostate{}, eng));
				value = member_now(owner.deref(), link(links).member_id, eng);
			}
			return value;
		}

	private:
		// What the base holds: a variable's value, or a host object's data member a method of a class over it names bare; null where there is none
		script_value named_now(const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbols) const {
			if (const script_value* const held = variable(caller, env, eng, symbols)) { return *held; }
			const script_value* const self = base()->get_type() == node_type::identifier_expr ? ref_this_storage(caller, env, symbols) : nullptr;
			return self ? member_now(self->deref(), static_cast<const identifier_expr*>(base())->symbol_id, eng) : script_value(std::monostate{}, eng);
		}

		const script_value* variable(const caller_frame_view& caller, environment* env, engine* eng, string_symbolizer* symbols) const {
			const expression* const named = base();
			if (named->get_type() == node_type::identifier_expr) {
				std::optional<checked_result<void>> refused;
				return ref_identifier_storage(static_cast<const identifier_expr*>(named), caller, env, eng, symbols, refused);
			}
			if (named->get_type() == node_type::this_expr) { return ref_this_storage(caller, env, symbols); }
			if (!from_variable() || !env) { return nullptr; }
			auto cell = static_member_lvalue(*eng, static_cast<const member_expr*>(named), *env, *symbols, caller.access_context(env));
			return cell && *cell ? cell->value() : nullptr;
		}

		// under a stamp no value of a program has
		static script_value holding(script_value held, size_t links, engine* eng) {
			script_value result = script_value::make_array(nullptr, eng, 2);
			result.as_array().push_back(std::move(held));
			result.as_array().push_back(script_value(static_cast<script_int>(links), eng));
			result.set_type_info(engine_access::get_type_info_invalid(*eng));
			return result;
		}

		static size_t take_held(const script_value& kept, script_value& value) {
			value = kept.unchecked_as_array()[0];
			return static_cast<size_t>(kept.unchecked_as_array()[1].as_int());
		}

		static bool reads_script_field(const script_value& owner, const member_expr& link, string_symbolizer* symbols) {
			if (!owner.is_object() || owner.is_null()) { return false; }
			const auto instance = const_cast<script_value&>(owner).get_class_instance();
			return instance && instance->find_field_value(link.member_id) && ref_field_is_script_backed(instance, link.member_id) &&
			       !ref_field_has_user_accessor(instance, link.member_id, symbols, class_definition::k_user_getter);
		}

		// The field, declared a class no host class is in the line of, holds the object it has until its owner dies: an assignment writes it
		static bool holds_one_object(const script_value& owner, uint64_t member_id, engine* eng) {
			const class_definition* const cls = const_cast<script_value&>(owner).get_class_instance()->get_class_definition();
			const type_info_ptr declared = cls ? cls->get_field_declared_type(member_id) : nullptr;
			const auto held = declared && declared->base_type == script_value_type::jai_object_type && !declared->is_enum ? engine_access::get_class_definition(eng, declared->type_name) : nullptr;
			if (!held) { return false; }
			const std::vector<const class_definition*> line = held->class_family();
			return std::all_of(line.begin(), line.end(), [](const class_definition* cd) { return cd->assigned_in_place(); });
		}

		// A host object's data member; what an accessor gives, the host's or a script's, is no field
		static const host_member_lane* host_data_member(const script_value& owner, uint64_t member_id, engine* eng) {
			const cpp_property_site site = resolve_cpp_property(owner, member_id, eng);
			return site && site.accessor_class && !cpp_property_has_script_override(site) ? site.accessor_class->host_member_lane_for(member_id) : nullptr;
		}

		// A member read with no code run: null where that takes some
		static script_value member_now(const script_value& owner, uint64_t member_id, engine* eng) {
			const auto instance = owner.is_object() && !owner.is_null() ? const_cast<script_value&>(owner).get_class_instance() : nullptr;
			const script_value* const field = instance ? instance->find_field_value(member_id) : nullptr;
			if (field && !field->is_null()) { return *field; }
			const host_member_lane* const lane = host_data_member(owner, member_id, eng);
			const void* const member = lane && lane->locate ? lane->locate(*lane, owner) : nullptr;
			return member && host_member_serves(*lane, member) ? lane->read(member, eng) : script_value(std::monostate{}, eng);
		}

		const member_expr& link(size_t i) const {   // the outer one first
			const expression* result = receiver_;
			while (i-- > 0) { result = static_cast<const member_expr*>(result)->object.get(); }
			return *static_cast<const member_expr*>(result);
		}

		const expression* receiver_;
		const member_expr* reset_;   // the call's callee where that is a reset()
		size_t links_ = 0;
	};

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_RECEIVER_PATH_HPP__
