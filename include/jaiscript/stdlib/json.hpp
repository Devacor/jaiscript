#pragma once

#include <jaiscript/core/engine.hpp>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace jai {
namespace stdlib {

	// The script handles one load resolves: {"$id": N, "$type": T, "$val": fields} at an object's first appearance in write order,
	// {"$id": N} after it, and the weak {"$ref": N} twins alias one object per id across the archive. A load visits keys in map
	// order, not write order, so an id met before its object finds the object's archived form by index
	struct archive_handles {
		const script_value* root = nullptr;
		std::unordered_map<script_int, script_value> loaded;
		std::unordered_map<script_int, script_value> payloads;
		std::unordered_set<script_int> loading;
		const std::unordered_map<const script_map*, std::vector<script_value>>* container_keys = nullptr;   // binary_archive_reader::written_container_keys
		bool indexed = false;
	};

	// A typed load (engine::load_rule) refusing a saved value: the whole text, led by the load's caller
	class typed_load_refusal : public runtime_error {
	public:
		using runtime_error::runtime_error;
	};

	// The class name an instance record gives ({"$type": name, "$val": {...}}, "$version" beside them or not), null for any
	// other map: what a load rebuilds as an object when the program has the class, and leaves a map when it has not
	const std::string* unread_instance_record(const script_map& map);

	// What a load says of a text or an int that is no value of the enum it was saved for ('lava' is not a value of 'Dir'); empty
	// for any other kind of value, which the slot's own refusal names
	std::string enum_misfit_text(const type_info& a_enum, const script_value& a_given);

	// handle_id: the archive id a handle's object is loading under, registered as soon as it is constructed so a cycle back to it resolves
	script_value reconstruct_archive_value(engine* eng, const script_value& value, bool json_string_keys, archive_handles& handles,
	                                       script_int handle_id = 0);

	// One archive's script value back to live values: classes by name, handles by id
	script_value load_archive_value(engine* eng, const script_value& value, bool json_string_keys,
	                                const std::unordered_map<const script_map*, std::vector<script_value>>* container_keys = nullptr);
	// What from_json(text) answers: the parse, its archive records rebuilt
	script_value parse_json_text(engine* eng, const std::string& json);

	// A constructed object's saved values, in the class's property order (base first; unknown keys ignored, a missing
	// key keeps the constructed value): a script field writes its storage, a C++ property its binding, and a value that
	// does not fit converts as hot reload's retype does or keeps the constructed value (record_field_migration); under a typed
	// load (engine::load_rule) it is stored by the record's rule or refused (typed_load_refusal)
	void load_saved_fields(engine* eng, const script_value& instance, const script_map& saved,
	                       const std::function<script_value(const script_value&)>& transform);

    // json:: and the archive functions (source/implementation/stdlib/json.cpp)
    void register_json_functions(engine& eng_ref);

} // namespace stdlib
} // namespace jai
