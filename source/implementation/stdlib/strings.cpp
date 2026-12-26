#include <jaiscript/stdlib/strings.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/script_namespace.hpp>
#include <jaiscript/detail/utf8.hpp>
#include <jaiscript/detail/utf8_text.hpp>
#include <jaiscript/detail/builtin_methods.hpp>
#include <cctype>
#include <string>
#include <vector>
#include <span>
#include <memory>

namespace jai {
namespace stdlib {

    // string:: namespace — NON-MUTATING transforms. The method forms
    // (s.to_lower() / s.to_upper()) mutate the receiver in place; these take the
    // string as an argument and return a new one, leaving the argument untouched.
    // ASCII byte semantics (chars are bytes 0..255 under the promotion rules).
    void register_string_functions(engine& eng_ref) {
        detail::engine_access::library_names own_names(eng_ref);
        const uint64_t space_id = detail::engine_access::symbolize(eng_ref, "string");
        auto& ns = detail::engine_access::script_namespaces(eng_ref)[space_id];
        if (!ns) { ns = std::make_shared<script_namespace_data>(); }
        engine* eng = &eng_ref;
        constexpr auto text = script_value_type::jai_string_type;
        constexpr auto integer = script_value_type::jai_int_type;
        constexpr auto any = script_value_type::jai_null_type;
        auto sign = [&](const char* name, host_entry_signature sig) { ns->signatures[detail::engine_access::symbolize(eng_ref, name)] = std::move(sig); };
        detail::engine_access::set_namespace_entry(eng_ref, space_id, detail::engine_access::symbolize(eng_ref, "whitespace"), script_value(std::string(k_whitespace_text), eng));
        sign("to_lower", {1, 1, {text}, any, true});
        sign("to_upper", {1, 1, {text}, any, true});
        sign("from_code", {1, 1, {integer}, text, false});
        sign("is_valid_utf8", {1, 1, {text}, script_value_type::jai_bool_type, false});
        sign("join", {1, 2, {script_value_type::jai_array_type, text}, any, false});
        sign("trim", {1, 1, {text}, any, true});
        sign("replace", {3, 3, {text, text, text}, any, true});
        sign("repeat", {2, 2, {text, integer}, any, true});
        sign("pad_left", {2, 3, {text, integer, any}, any, true});
        sign("pad_right", {2, 3, {text, integer, any}, any, true});
        sign("append", {2, 255, {text, text}, any, true});
        for (const char* twin : {"to_lower", "to_upper", "trim", "replace", "repeat", "pad_left", "pad_right", "append"}) {
            auto& signature = ns->signatures[detail::engine_access::symbolize(eng_ref, twin)];
            signature.nodiscard = true;
            signature.in_place_twin = true;
        }

        // the rest of the namespace's free functions: each checks its arguments and returns a new value
        using R = checked_result<script_value>;
        using args_view = std::span<const script_value* const>;
        // each function's entry, and its host direct row: a vm call site runs it over the arguments where they are (no vector)
        auto def = [&](const char* name, auto fn) {
            using F = decltype(fn);
            struct entry { engine* e; F fn; };
            auto held = std::make_shared<entry>(entry{eng, fn});
            script_value value = script_value::make_function(
                [held](const std::vector<script_value>& raw) -> R {
                    std::vector<const script_value*> args;
                    args.reserve(raw.size());
                    for (const auto& a : raw) { args.push_back(&a.deref()); }
                    return held->fn(held->e, args_view(args.data(), args.size()));
                }, &eng_ref);
            detail::engine_access::set_namespace_entry(eng_ref, space_id, detail::engine_access::symbolize(eng_ref, name), value);
            eng_ref.add_host_direct(value, engine::host_direct_any_arity, [](const void* target, const script_value* raw, size_t count) -> R {
                const entry& h = *static_cast<const entry*>(target);
                const script_value* args[8];
                for (size_t i = 0; i < count; ++i) { args[i] = &raw[i]; }   // a direct row never sees a reference
                return h.fn(h.e, args_view(args, count));
            }, held.get());
        };
        auto count_error = [](const char* text) { return R(make_error_code(runtime_error_code::argument_count_mismatch), text); };   // static texts: the result holds a view
        auto type_error = [](const char* text) { return R(make_error_code(runtime_error_code::type_mismatch), text); };
        def("to_lower", [=](engine* e, args_view a) -> R {
            if (a.size() != 1) { return count_error("string::to_lower expects exactly 1 argument"); }
            if (!a[0]->is_text()) { return type_error("string::to_lower expects a string argument"); }
            std::string out = a[0]->is_utf8_string() ? a[0]->unchecked_as_utf8().bytes : a[0]->as<std::string>();
            detail::ascii_to_lower(out);
            if (detail::work_meter work(e); work.spend_bytes(out.size())) [[unlikely]] { return work.spent(); }
            return a[0]->is_utf8_string() ? script_value::make_utf8(std::move(out), e) : script_value(std::move(out), e);
        });
        def("to_upper", [=](engine* e, args_view a) -> R {
            if (a.size() != 1) { return count_error("string::to_upper expects exactly 1 argument"); }
            if (!a[0]->is_text()) { return type_error("string::to_upper expects a string argument"); }
            std::string out = a[0]->is_utf8_string() ? a[0]->unchecked_as_utf8().bytes : a[0]->as<std::string>();
            detail::ascii_to_upper(out);
            if (detail::work_meter work(e); work.spend_bytes(out.size())) [[unlikely]] { return work.spent(); }
            return a[0]->is_utf8_string() ? script_value::make_utf8(std::move(out), e) : script_value(std::move(out), e);
        });

		def("append", [=](engine* a_engine, args_view a_args) -> R {
			if (a_args.size() < 2) { return count_error("string::append expects at least 2 text arguments"); }
			size_t size = 0;
			for (const auto* argument : a_args) {
				if (!argument->is_text()) { return type_error("string::append expects text arguments"); }
				size += argument->unchecked_text().size();
			}
			if (!detail::builtin_memory_admits(a_engine, size)) [[unlikely]] { return detail::builtin_memory_cap(a_engine); }
			std::string result;
			result.reserve(size);
			for (const auto* argument : a_args) { result.append(argument->unchecked_text()); }
			if (detail::work_meter work(a_engine); work.spend_bytes(result.size())) [[unlikely]] { return work.spent(); }
			return a_args[0]->is_utf8_string() ? script_value::make_utf8(std::move(result), a_engine) : script_value(std::move(result), a_engine);
		});
        def("from_code", [=](engine* e, args_view a) -> R {
            if (a.size() != 1) return count_error("string::from_code expects exactly 1 argument");
            if (!a[0]->is_int()) return type_error("string::from_code expects an int code point");
            const script_int cp = a[0]->unchecked_as_int();
            std::string out;
            if (cp < 0 || !detail::utf8::encode(static_cast<uint32_t>(cp), out)) {
                return R(make_error_code(runtime_error_code::invalid_operation), "string::from_code expects a Unicode code point (0 to 0x10FFFF, no surrogate)");
            }
            return script_value(std::move(out), e);
        });
        def("is_valid_utf8", [=](engine* e, args_view a) -> R {
            if (a.size() != 1) return count_error("string::is_valid_utf8 expects exactly 1 argument");
            if (!a[0]->is_text()) return type_error("string::is_valid_utf8 expects a string argument");
            const std::string& s = a[0]->unchecked_text();
            for (size_t at = 0; at < s.size();) { const auto st = detail::utf8::decode(s, at); if (!st.valid) return script_value(false, e); at += st.length; }
            return script_value(true, e);
        });
        def("join", [=](engine* e, args_view a) -> R {
            if (a.size() < 1 || a.size() > 2) return count_error("string::join expects 1 or 2 arguments (parts, [separator])");
            if (!a[0]->is_array()) return type_error("string::join expects an array of strings");
            std::string sep;
            if (a.size() == 2) { if (!a[1]->is_text()) return type_error("string::join separator must be a string"); sep = a[1]->unchecked_text(); }
            std::string out; bool first = true, bad = false, denied = false, spent = false, utf8 = a.size() == 2 && a[1]->is_utf8_string();
            detail::work_meter work(e);
            if (const script_array* node = a[0]->unchecked_array_node(); node->kind() == script_array::kind_t::str) {   // the texts where they are
                // the joined size charged and reserved at once, as the join method does
                const auto& strs = node->strs();
                size_t total = strs.size() > 1 ? sep.size() * (strs.size() - 1) : 0;
                for (const auto& h : strs) { total += h->size(); }
                if (!detail::builtin_memory_admits(e, total)) [[unlikely]] { return detail::builtin_memory_cap(e); }
                out.reserve(total);
                for (const auto& h : strs) {
                    if (work.spend(1 + (sep.size() + h->size()) / detail::k_work_unit_bytes)) [[unlikely]] { return work.spent(); }
                    if (!first) out += sep;
                    out += *h; first = false;
                }
                return utf8 ? script_value::make_utf8(std::move(out), e) : script_value(std::move(out), e);
            }
            a[0]->unchecked_array_node()->for_each(e, [&](const script_value& el) {
                const script_value& v = el.deref();
                if (bad || denied || spent) { return; }
                if (!v.is_text()) { bad = true; return; }
                if (work.spend(1 + (sep.size() + v.unchecked_text().size()) / detail::k_work_unit_bytes)) [[unlikely]] { spent = true; return; }
                if (!detail::builtin_memory_admits(e, out.size() + (first ? 0 : sep.size()) + v.unchecked_text().size())) [[unlikely]] { denied = true; return; }
                if (!first) out += sep;
                out += v.unchecked_text(); first = false; utf8 = utf8 || v.is_utf8_string();
            });
            if (bad) return type_error("string::join expects an array of strings");
            if (spent) [[unlikely]] { return work.spent(); }
            if (denied) [[unlikely]] { return detail::builtin_memory_cap(e); }
            return utf8 ? script_value::make_utf8(std::move(out), e) : script_value(std::move(out), e);
        });
        def("trim", [=](engine* e, args_view a) -> R {
            if (a.size() != 1) return count_error("string::trim expects exactly 1 argument");
            if (!a[0]->is_text()) return type_error("string::trim expects a string argument");
            const std::string& s = a[0]->unchecked_text();
            const auto space = is_string_whitespace;
            size_t b = 0, n = s.size();
            while (b < n && space(s[b])) ++b;
            while (n > b && space(s[n - 1])) --n;
            return a[0]->is_utf8_string() ? script_value::make_utf8(s.substr(b, n - b), e) : script_value(s.substr(b, n - b), e);
        });
        def("replace", [=](engine* e, args_view a) -> R {
            if (a.size() != 3) return count_error("string::replace expects exactly 3 arguments (s, from, to)");
            if (!a[0]->is_text() || !a[1]->is_text() || !a[2]->is_text()) return type_error("string::replace expects string arguments");
            const std::string& s = a[0]->unchecked_text(); const std::string& from = a[1]->unchecked_text(); const std::string& to = a[2]->unchecked_text();
            if (from.empty()) return a[0]->is_utf8_string() ? script_value::make_utf8(s, e) : script_value(s, e);
            std::string out; size_t at = 0, hit;
            detail::work_meter work(e);
            if (work.spend_bytes(s.size())) [[unlikely]] { return work.spent(); }
            while ((hit = s.find(from, at)) != std::string::npos) {
                if (work.spend(1 + (hit - at + to.size()) / detail::k_work_unit_bytes)) [[unlikely]] { return work.spent(); }
                if (!detail::builtin_memory_admits(e, out.size() + (hit - at) + to.size())) [[unlikely]] { return detail::builtin_memory_cap(e); }
                out.append(s, at, hit - at); out += to; at = hit + from.size();
            }
            if (!detail::builtin_memory_admits(e, out.size() + s.size() - at)) [[unlikely]] { return detail::builtin_memory_cap(e); }
            out.append(s, at, std::string::npos);
            return a[0]->is_utf8_string() ? script_value::make_utf8(std::move(out), e) : script_value(std::move(out), e);
        });
        def("repeat", [=](engine* e, args_view a) -> R {
            if (a.size() != 2) return count_error("string::repeat expects exactly 2 arguments (s, count)");
            if (!a[0]->is_text()) return type_error("string::repeat expects a string first argument");
            if (!a[1]->is_int()) return type_error("string::repeat count must be an integer");
            const std::string& s = a[0]->unchecked_text(); const script_int n = a[1]->unchecked_as_int();
            if (n < 0) return R(make_error_code(runtime_error_code::invalid_operation), "string::repeat count cannot be negative");
            if (!detail::builtin_memory_admits(e, s.size(), detail::saturating_count(n))) [[unlikely]] { return detail::builtin_memory_cap(e); }
            std::string out; out.reserve(detail::saturating_text_size(s.size(), detail::saturating_count(n)));
            detail::work_meter work(e);
            for (script_int k = 0; k < n; ++k) {
                out += s;
                if (work.spend(1 + s.size() / detail::k_work_unit_bytes)) [[unlikely]] { return work.spent(); }
            }
            return a[0]->is_utf8_string() ? script_value::make_utf8(std::move(out), e) : script_value(std::move(out), e);
        });
        struct pad_texts { const char* name; const char* count; const char* first; const char* width; const char* fill; bool left; };
        for (const pad_texts& pt : {
                pad_texts{"pad_left", "string::pad_left expects 2 or 3 arguments (s, width, [fill])", "string::pad_left expects a string first argument", "string::pad_left width must be an integer", "string::pad_left fill must be a char or a non-empty string", true},
                pad_texts{"pad_right", "string::pad_right expects 2 or 3 arguments (s, width, [fill])", "string::pad_right expects a string first argument", "string::pad_right width must be an integer", "string::pad_right fill must be a char or a non-empty string", false}}) {
            def(pt.name, [=](engine* e, args_view a) -> R {
                if (a.size() < 2 || a.size() > 3) return count_error(pt.count);
                if (!a[0]->is_text()) return type_error(pt.first);
                if (!a[1]->is_int()) return type_error(pt.width);
                std::string fill = " ";
                if (a.size() == 3) {
                    if (a[2]->is_char()) { fill = std::string(1, a[2]->unchecked_as_char()); }
                    else if (a[2]->is_text() && !a[2]->unchecked_text().empty()) { fill = a[2]->unchecked_text(); }
                    else { return type_error(pt.fill); }
                }
                std::string s = a[0]->unchecked_text(); const script_int w = a[1]->unchecked_as_int();
                size_t len = s.size();
                if (a[0]->is_utf8_string()) { len = 0; for (size_t at = 0; at < s.size(); ++len) { at += detail::utf8::decode(s, at).length; } }   // a utf8_string pads to a width in characters
                if (w > static_cast<script_int>(len)) {
                    const size_t pad = detail::saturating_count(w) - len;
                    const bool characters = a[0]->is_utf8_string();
                    if (!detail::builtin_memory_admits(e, pad, characters ? fill.size() : 1)) [[unlikely]] { return detail::builtin_memory_cap(e); }
                    const std::string side = detail::utf8::tiled(fill, pad, characters);   // the method's rule (pad_text): the fill tiles from its start
                    s.insert(pt.left ? 0 : s.size(), side);
                    if (detail::work_meter work(e); work.spend_bytes(s.size())) [[unlikely]] { return work.spent(); }
                }
                return a[0]->is_utf8_string() ? script_value::make_utf8(std::move(s), e) : script_value(std::move(s), e);
            });
        }
    }

} // namespace stdlib
} // namespace jai

