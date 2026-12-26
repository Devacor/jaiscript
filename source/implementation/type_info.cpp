#include "../../include/jaiscript/core/type_info.hpp"
#include "../../include/jaiscript/detail/type_name_key.hpp"
#include <sstream>

namespace jai {

std::string detail::type_name_key(std::string_view a_text) {
    std::string result;
    result.reserve(a_text.size());
    for (const char c : a_text) {
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f' && c != '\v') { result += c; }
    }
    return result;
}

namespace {
// While a parallel region runs the symbolizer is frozen: a type name the barrier did not intern is held in the region's store until
// the region closes (an insert would move the tables the other workers read)
uint64_t type_name_id(string_symbolizer& symbolizer, const std::string& name) {
    if (symbolizer.frozen()) [[unlikely]] { return symbolizer.intern_type_name_in_region(name); }
    return symbolizer.intern(name);
}

// a type without type parameters, or a reference, by its referent as a script spells it (var&, array<int>&)
std::string leaf_canonical_name(const type_info& t) {
    switch (t.base_type) {
        case script_value_type::jai_int_type: return t.is_byte_element() || t.is_enum ? t.type_name : "int";
        case script_value_type::jai_float_type: return "float";
        case script_value_type::jai_string_type: return "string";
        case script_value_type::jai_utf8_string_type: return "utf8_string";
        case script_value_type::jai_vec2_type: return "math::vec2";
        case script_value_type::jai_vec3_type: return "math::vec3";
        case script_value_type::jai_vec4_type: return "math::vec4";
        case script_value_type::jai_color_type: return "math::color";
        case script_value_type::jai_ivec2_type: return "math::ivec2";
        case script_value_type::jai_ivec3_type: return "math::ivec3";
        case script_value_type::jai_bool_type: return "bool";
        case script_value_type::jai_char_type: return "char";
        case script_value_type::jai_null_type: return "void";
        case script_value_type::jai_any_type: return "any";
        case script_value_type::jai_reference_type: return (t.element_type() ? t.element_type()->spelling() : std::string("auto")) + "&";
        case script_value_type::jai_object_type:
            return t.type_name;  // Use registered class name
        default:
            return t.type_name.empty() ? "unknown" : t.type_name;
    }
}
}

namespace {
bool name_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
}

bool template_name_arguments(std::string_view name, std::string_view& base, std::vector<std::string_view>& arguments) {
    const size_t open = name.find('<');
    if (open == std::string_view::npos || open == 0 || name.back() != '>') { return false; }
    base = name.substr(0, open);
    arguments.clear();
    int depth = 0;
    size_t start = open + 1;
    const auto cut = [&](size_t end) {
        std::string_view argument = name.substr(start, end - start);
        while (!argument.empty() && name_space(argument.front())) { argument.remove_prefix(1); }
        while (!argument.empty() && name_space(argument.back())) { argument.remove_suffix(1); }
        arguments.push_back(argument);
        start = end + 1;
    };
    for (size_t i = open; i < name.size(); ++i) {
        const char c = name[i];
        if (c == '<' || c == '(') { ++depth; }
        else if (c == '>' || c == ')') {
            if (--depth == 0) {
                if (i + 1 != name.size()) { return false; }
                cut(i);
            }
        } else if (c == ',' && depth == 1) { cut(i); }
    }
    return depth == 0;
}

script_value_type sized_number_kind(std::string_view spelling) {
    if (spelling == "float32") { return script_value_type::jai_float_type; }
    std::string_view width = spelling;
    if (width.substr(0, 4) == "uint") { width.remove_prefix(4); }
    else if (width.substr(0, 3) == "int" && width.size() > 3) { width.remove_prefix(3); }   // int itself is the script's own
    else { return script_value_type::jai_null_type; }
    return width.empty() || width == "8" || width == "16" || width == "32" ? script_value_type::jai_int_type : script_value_type::jai_null_type;
}

size_t class_qualifier_cut(std::string_view name) {
    int depth = 0;
    for (size_t i = name.size(); i-- > 1;) {
        const char c = name[i];
        if (c == '>' || c == ')') { ++depth; }
        else if (c == '<' || c == '(') { --depth; }
        else if (depth == 0 && c == ':' && name[i - 1] == ':') { return i - 1; }
    }
    return std::string_view::npos;
}

// A composite type names its parameters on an explicit work list: the parser names each level of a nested type while the
// levels around it are still on the stack, so the name never recurses
std::string type_info::canonical_name() const {
    switch (base_type) {
        case script_value_type::jai_array_type: case script_value_type::jai_map_type: case script_value_type::jai_shared_ptr_type:
        case script_value_type::jai_weak_ptr_type: case script_value_type::jai_function_type:
            break;
        default:
            return leaf_canonical_name(*this);
    }
    struct piece { const type_info* type; const char* text; };   // a type still to name, else text to append
    std::vector<piece> pending;
    pending.reserve(8);
    pending.push_back({this, nullptr});
    auto text = [&](const char* t) { pending.push_back({nullptr, t}); };
    auto part = [&](const type_info_ptr& t, const char* absent) {
        if (t) { pending.push_back({t.ptr, nullptr}); } else { text(absent); }
    };
    std::string result;
    while (!pending.empty()) {
        const piece next = pending.back();
        pending.pop_back();
        if (!next.type) {
            result += next.text;
            continue;
        }
        const type_info& t = *next.type;
        switch (t.base_type) {
            case script_value_type::jai_array_type:
                text(">");
                part(t.element_type(), "");
                text("array<");
                break;
            case script_value_type::jai_map_type:
                text(">");
                part(t.value_type(), "");
                text(",");
                part(t.key_type(), "");
                text("map<");
                break;
            case script_value_type::jai_shared_ptr_type:
                // spelled in full: the id is this name interned, and a handle type must not
                // share the pointee class's id (array<shared_ptr<Foo>> is not array<Foo>)
                if (t.element_type()) {
                    text(">");
                    part(t.element_type(), "");
                    text("shared_ptr<");
                } else if (t.type_name == "shared_ptr") {
                    result += t.type_name;
                } else {
                    result += "shared_ptr<";
                    result += t.type_name;
                    result += ">";
                }
                break;
            case script_value_type::jai_weak_ptr_type:
                text(">");
                part(t.element_type(), "");
                text("weak_ptr<");
                break;
            case script_value_type::jai_function_type:
                if (t.type_params.empty()) {   // the `function` spelling: any callable or null
                    result += "function";
                    break;
                }
                // a signature names var as written and a T& parameter by its T
                text(">");
                text(")");
                for (size_t i = t.type_params.size(); i-- > 1;) {
                    const type_info* arg = t.type_params[i].get();
                    if (arg && arg->base_type == script_value_type::jai_reference_type) {
                        text("&");
                        arg = arg->element_type().get();
                    }
                    if (!arg || arg->base_type == script_value_type::jai_any_type) { text("var"); } else { pending.push_back({arg, nullptr}); }
                    if (i > 1) { text(","); }
                }
                text("(");
                if (t.return_type() && t.return_type()->base_type == script_value_type::jai_any_type) { text("var"); } else { part(t.return_type(), "void"); }
                text("function<");
                break;
            default:
                result += leaf_canonical_name(t);
                break;
        }
    }
    return result;
}


std::string type_info::spelling() const {
    auto element = [](const type_info_ptr& t) { return t ? t->spelling() : std::string("var"); };
    switch (base_type) {
        case script_value_type::jai_any_type: return "var";
        case script_value_type::jai_array_type:
            return element_type() ? "array<" + element_type()->spelling() + ">" : std::string("array");
        case script_value_type::jai_map_type:
            if (!key_type() && !value_type()) { return "map"; }
            return "map<" + element(key_type()) + "," + element(value_type()) + ">";
        case script_value_type::jai_weak_ptr_type:
            return element_type() ? "weak_ptr<" + element_type()->spelling() + ">" : std::string("weak_ptr");
        case script_value_type::jai_shared_ptr_type:
            return element_type() ? "shared_ptr<" + element_type()->spelling() + ">" : canonical_name();
        default:
            return canonical_name();
    }
}

std::string type_info::instance_name(std::string_view base, const std::vector<type_info_ptr>& arguments) {
    std::vector<std::string> spellings;
    spellings.reserve(arguments.size());
    for (const auto& argument : arguments) { spellings.push_back(argument ? argument->spelling() : std::string("auto")); }
    return template_instance_name(base, spellings);
}

type_info type_info::make_int(string_symbolizer& symbolizer) {
    type_info info(script_value_type::jai_int_type);
    info.type_name = "int";
    info.native_size = sizeof(script_int);
    info.is_signed = true;
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_float(string_symbolizer& symbolizer) {
    type_info info(script_value_type::jai_float_type);
    info.type_name = "float";
    info.native_size = sizeof(script_float);
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_string(string_symbolizer& symbolizer) {
    type_info info(script_value_type::jai_string_type);
    info.type_name = "string";
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_utf8_string(string_symbolizer& symbolizer) {
    type_info info(script_value_type::jai_utf8_string_type);
    info.type_name = "utf8_string";
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_math(string_symbolizer& symbolizer, script_value_type kind) {
    type_info info(kind);
    info.type_name = math_type_name(kind);
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_profile_section(string_symbolizer& symbolizer) {
    type_info info(script_value_type::jai_profile_section_type);
    info.type_name = "profile::section";
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_bool(string_symbolizer& symbolizer) {
    type_info info(script_value_type::jai_bool_type);
    info.type_name = "bool";
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_char(string_symbolizer& symbolizer) {
    type_info info(script_value_type::jai_char_type);
    info.type_name = "char";
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_void(string_symbolizer& symbolizer) {
    type_info info(script_value_type::jai_null_type);
    info.type_name = "void";
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_any(string_symbolizer& symbolizer) {
    type_info info(script_value_type::jai_any_type);
    info.type_name = "any";
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_invalid(string_symbolizer& symbolizer) {
    type_info info(script_value_type::jai_invalid_type);
    info.type_name = "invalid";
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_int8(string_symbolizer& symbolizer) {
    auto info = make_int(symbolizer);
    info.type_name = "int8";
    info.native_size = 1;
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_uint8(string_symbolizer& symbolizer) {
    auto info = make_int(symbolizer);
    info.type_name = "uint8";
    info.native_size = 1;
    info.is_signed = false;
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_array(string_symbolizer& symbolizer, type_info_ptr element_type) {
    type_info info(script_value_type::jai_array_type);
    info.type_name = "array";
    info.local_only = element_type && element_type->local_only;
    info.type_params.push_back(element_type);
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_map(string_symbolizer& symbolizer, type_info_ptr keyType, type_info_ptr valueType) {
    type_info info(script_value_type::jai_map_type);
    info.type_name = "map";
    info.local_only = (keyType && keyType->local_only) || (valueType && valueType->local_only);
    info.type_params.push_back(keyType);
    info.type_params.push_back(valueType);
    info.id = type_name_id(symbolizer, info.canonical_name());
    info.derive_map_key_facts();
    return info;
}

void type_info::derive_map_key_facts() {
    const type_info* key = type_params.empty() ? nullptr : type_params[0].get();
    const script_value_type k = key ? key->base_type : script_value_type::jai_any_type;
    map_key_cannot_refuse = k == script_value_type::jai_any_type || k == script_value_type::jai_float_type || k == script_value_type::jai_bool_type ||
                            k == script_value_type::jai_char_type || k == script_value_type::jai_string_type ||
                            (k == script_value_type::jai_int_type && !key->is_enum && key->type_name == "int");   // an enum's int type bears its name
    map_plain_value_type = map_key_cannot_refuse && type_params.size() > 1 ? type_params[1] : type_info_ptr{};
    map_key_miss_index = 0xFF;   // the indices container_enforce.hpp asserts
    if (base_type == script_value_type::jai_map_type && key && k != script_value_type::jai_any_type) {
        switch (key->is_enum ? script_value_type::jai_invalid_type : k) {
            case script_value_type::jai_int_type: map_key_miss_index = 1; break;
            case script_value_type::jai_float_type: map_key_miss_index = 2; break;
            case script_value_type::jai_string_type: map_key_miss_index = 3; break;
            case script_value_type::jai_char_type: map_key_miss_index = 4; break;
            case script_value_type::jai_bool_type: map_key_miss_index = 5; break;
            case script_value_type::jai_utf8_string_type: map_key_miss_index = 16; break;
            default: map_key_miss_index = 0xFE; break;
        }
    }
}

type_info type_info::make_object(string_symbolizer& symbolizer, std::string_view className) {
    type_info info(script_value_type::jai_object_type, className);
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_weak_ptr(string_symbolizer& symbolizer, type_info_ptr pointee_type) {
    type_info info(script_value_type::jai_weak_ptr_type);
    info.local_only = pointee_type && pointee_type->local_only;
    info.type_params.push_back(pointee_type);
    info.type_name = "weak_ptr";  // Keep generic name for lookups
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_shared_ptr(string_symbolizer& symbolizer, type_info_ptr pointee_type) {
    type_info info(script_value_type::jai_shared_ptr_type);
    info.local_only = pointee_type && pointee_type->local_only;
    info.type_params.push_back(pointee_type);
    // Use inner type's name for canonical name (matches parser behavior)
    info.type_name = pointee_type ? pointee_type->type_name : "shared_ptr";
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_reference(string_symbolizer& symbolizer, type_info_ptr referenced_type) {
    type_info info(script_value_type::jai_reference_type);
    info.local_only = referenced_type && referenced_type->local_only;
    info.type_name = referenced_type ? referenced_type->type_name + "&" : "auto&";
    info.type_params.push_back(referenced_type);
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_cpp_bound(string_symbolizer& symbolizer, type_info_ptr bound_type) {
    type_info info(script_value_type::jai_cpp_bound_type);
    info.local_only = bound_type && bound_type->local_only;
    info.type_params.push_back(bound_type);
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_callable(string_symbolizer& symbolizer) {
    type_info info(script_value_type::jai_function_type);
    info.type_name = "function";
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_function(string_symbolizer& symbolizer, type_info_ptr return_type, std::vector<type_info_ptr> arg_types) {
    type_info info(script_value_type::jai_function_type);
    info.local_only = return_type && return_type->local_only;
    for (const auto& arg : arg_types) {
        if (arg && arg->local_only) { info.local_only = true; break; }
    }
    info.type_params.push_back(return_type);
    info.type_params.insert(info.type_params.end(), arg_types.begin(), arg_types.end());
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_coroutine(string_symbolizer& symbolizer, type_info_ptr yield_type) {
    type_info info(script_value_type::jai_object_type);
    info.is_coroutine = true;
    info.local_only = yield_type && yield_type->local_only;
    const bool dynamic = !yield_type || yield_type->base_type == script_value_type::jai_any_type;
    info.type_name = "coroutine<" + (dynamic ? std::string("var") : yield_type->canonical_name()) + ">";
    info.type_params.push_back(yield_type);
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_native_int(string_symbolizer& symbolizer, size_t native_size, bool is_signed) {
    auto info = make_int(symbolizer);
    info.native_size = native_size;
    info.is_signed = is_signed;
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

type_info type_info::make_native_float(string_symbolizer& symbolizer, size_t native_size) {
    auto info = make_float(symbolizer);
    info.native_size = native_size;
    info.id = type_name_id(symbolizer, info.canonical_name());
    return info;
}

std::string type_info::to_string() const {
    std::stringstream ss;
    
    switch (base_type) {
        case script_value_type::jai_null_type:
            return "null";
        case script_value_type::jai_int_type:
            return is_byte_element() ? type_name : "int";
        case script_value_type::jai_float_type:
            return "float";
        case script_value_type::jai_string_type:
            return "string";
        case script_value_type::jai_utf8_string_type:
            return "utf8_string";
        case script_value_type::jai_vec2_type:
        case script_value_type::jai_vec3_type:
        case script_value_type::jai_vec4_type:
        case script_value_type::jai_color_type:
        case script_value_type::jai_ivec2_type:
        case script_value_type::jai_ivec3_type:
            return math_type_name(base_type);
        case script_value_type::jai_char_type:
            return "char";
        case script_value_type::jai_bool_type:
            return "bool";
            
        case script_value_type::jai_array_type:
            if (!type_params.empty()) {
                ss << "array<" << type_params[0]->to_string() << ">";
            } else {
                ss << "array<unknown>";
            }
            return ss.str();
            
        case script_value_type::jai_map_type:
            if (type_params.size() >= 2) {
                ss << "map<" << type_params[0]->to_string() 
                   << ", " << type_params[1]->to_string() << ">";
            } else {
                ss << "map<unknown, unknown>";
            }
            return ss.str();
            
        case script_value_type::jai_object_type:
            return type_name.empty() ? "object" : type_name;
            
        case script_value_type::jai_function_type:
            ss << "function<";
            if (!type_params.empty()) {
                ss << type_params[0]->to_string() << "(";
                for (size_t i = 1; i < type_params.size(); ++i) {
                    if (i > 1) ss << ", ";
                    ss << type_params[i]->to_string();
                }
                ss << ")";
            } else {
                ss << "unknown()";
            }
            ss << ">";
            return ss.str();
            
        case script_value_type::jai_reference_type:
            if (!type_params.empty()) {
                ss << type_params[0]->to_string() << "&";
            } else {
                ss << "unknown&";
            }
            return ss.str();
            
        case script_value_type::jai_weak_ptr_type:
            if (!type_params.empty()) {
                ss << "weak_ptr<" << type_params[0]->to_string() << ">";
            } else {
                ss << "weak_ptr<unknown>";
            }
            return ss.str();

        case script_value_type::jai_profile_section_type:
            return "profile::section";

        default:
            return "unknown";
    }
}

bool type_info::equals(const type_info& other) const {
    if (this == &other) return true;
    if (base_type != other.base_type) {
        return false;
    }
    
    if (type_name != other.type_name) {
        return false;
    }
    
    if (type_params.size() != other.type_params.size()) {
        return false;
    }
    
    for (size_t i = 0; i < type_params.size(); ++i) {
        if (!type_params[i] || !other.type_params[i]) {
            if (type_params[i] != other.type_params[i]) {
                return false;
            }
        } else if (!type_params[i]->equals(*other.type_params[i])) {
            return false;
        }
    }
    
    return true;
}

// An enum_flags' value by text: {} for none, else its flags' names joined by '|' in any order, spaces around each
bool type_info::flags_number_of(const std::vector<std::string>& names, const std::vector<int64_t>& numbers, std::string_view text, int64_t& number) noexcept {
    const auto trimmed = [](std::string_view piece) {
        while (!piece.empty() && piece.front() == ' ') { piece.remove_prefix(1); }
        while (!piece.empty() && piece.back() == ' ') { piece.remove_suffix(1); }
        return piece;
    };
    if (trimmed(text) == "{}") { number = 0; return true; }
    int64_t result = 0;
    for (;;) {
        const size_t bar = text.find('|');
        const std::string_view name = trimmed(text.substr(0, bar));
        size_t i = 0;
        while (i < names.size() && names[i] != name) { ++i; }
        if (i == names.size()) { return false; }
        result |= numbers[i];
        if (bar == std::string_view::npos) { break; }
        text.remove_prefix(bar + 1);
    }
    number = result;
    return true;
}

} // namespace jai