#pragma once

#ifndef __JAISCRIPT_DETAIL_DECLARED_NAMES_HPP__
#define __JAISCRIPT_DETAIL_DECLARED_NAMES_HPP__

// What the texts an engine ran declare by each name: a function, a variable, a class, an enum or a member of any class or namespace, whatever its
// type (a getter _get_x declares x as well). A class's member is another name than a function or a variable spelled alike (member). The VM takes
// the checker's answer for a callee or a receiver where every name it reads has the one declaration, a member where its class answers for it, and
// keeps the names and the classes with the code (vm_compiler::rests_on): a later declaration of one of them drops the code
// (vm_backend::drop_outdated_code)

#include <jaiscript/core/overload_resolution.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/string_symbolizer.hpp>
#include <unordered_map>
#include <utility>

namespace jai::detail {

class declared_names {
public:
	static constexpr uint64_t k_member = uint64_t{1} << 63;   // above every symbol's number
	static constexpr uint64_t member(uint64_t id) { return id | k_member; }
	// An operator of the name that writes through the T& it takes its right operand by, in some class (operand_place.hpp), and any such operator
	static constexpr uint64_t k_operand = uint64_t{1} << 62, k_operands = k_member - 1;
	static constexpr uint64_t operand(uint64_t id) { return id | k_operand; }
	static constexpr uint64_t operand_class(uint64_t id) { return id | k_operand >> 1; }   // one that takes it by a T& of a class, writing or not

	// Beside a unit's number: its text runs in a block, whose names hide the program's there. The same file run at program scope is another unit
	static constexpr uint32_t k_in_block = uint32_t{1} << 31;

	// The unit's text (its number, 0 until its first run) is about to run. A name another unit's text or the host declares too has two
	// declarations from here on; one of the unit's own earlier text is a reload's, which this text's replaces: nothing stands on it until the
	// reload ran and the other units' proofs were stamped again (settle). True while a name of the unit waits for that
	bool declare(uint32_t unit, uint64_t& text, const std::vector<declaration_ptr>& declarations, string_symbolizer& symbols) {
		if (text == 0) { text = ++texts_; }
		unit_text& ran = units_[unit];
		if (ran.text != text) {
			ran.text = text;
			walk(declarations, {unit, text, moves_ + 1, false}, symbols);
		}
		return ran.waits;
	}
	// Drops what is kept of a unit no name's declaration is, so of a text of statements alone; false when one may be the unit's
	bool forget(uint32_t unit) {
		for (const uint32_t place : { unit, unit | k_in_block }) { if (const auto ran = units_.find(place); ran != units_.end() && ran->second.declares) { return false; } }
		units_.erase(unit);
		units_.erase(unit | k_in_block);
		return true;
	}
	void settle(uint32_t unit) {
		units_[unit].waits = false;
		for (auto& [id, r] : rows_) { if (r.unit == unit) { r.waits = false; } }
	}
	void host_declares(uint64_t id) {
		row& r = rows_[id];
		r.shared = r.text != 0;
		r.called = true;
		r.moved = ++moves_;
	}
	void move(const std::vector<uint64_t>& ids) {
		++moves_;
		for (const uint64_t id : ids) { rows_[id].moved = moves_; }
	}

	bool script_declares(uint64_t id) const { const row* r = find(id); return r && r->text != 0; }
	bool one(uint64_t id) const { const row* r = find(id); return !r || !(r->shared || r->twice || r->waits); }
	// one unit declares it, and no reload of that unit's is under way: what the checker read of it stands
	bool settled(uint64_t id) const { const row* r = find(id); return !r || !(r->shared || r->waits); }
	// a function outside every class has the name, or something of the host's: T(...) may be its call and not the class's construction
	bool called(uint64_t id) const { const row* r = find(id); return r && r->called; }
	// the one declaration of the name is this function's, or one that takes its arguments alike (a text parsed again)
	bool one(uint64_t id, const function_decl& function) const {
		const row* r = find(id);
		const auto declared = r && one(id) ? r->function.lock() : nullptr;
		return declared && same_signature(declared->parameters, function.parameters);
	}
	bool declared(uint64_t id) const { return find(id) != nullptr; }
	// a text that ran in a block may declare the name: a read there means the block's
	bool in_block(uint64_t id) const { const row* r = find(id); return r && (r->shared || (r->unit & k_in_block) != 0); }
	uint64_t moves() const noexcept { return moves_; }   // counts the declarations that changed a name's row
	bool moved_since(uint64_t id, uint64_t moves) const { const row* r = find(id); return r && r->moved > moves; }

	// a snapshot's names as they were: each one declared since moves once more
	void restore(const declared_names& before) {
		if (moves_ == before.moves_) { return; }
		const declared_names since = std::exchange(*this, before);
		texts_ = since.texts_;
		moves_ = since.moves_ + 1;
		for (const auto& [id, r] : since.rows_) { if (r.moved > before.moves_) { rows_[id].moved = moves_; } }
	}
	template<class Remap>
	void remap_functions(const Remap& remap) { for (auto& [id, r] : rows_) { r.function = remap(r.function.lock()); } }

private:
	struct row {
		uint64_t text = 0;    // that declared it last (0: only the host)
		uint64_t moved = 0;   // moves() as it did
		uint32_t unit = 0;
		bool twice = false;    // by that text
		bool shared = false;   // by two units, or a unit and the host: for good
		bool waits = false;
		bool called = false;
		std::weak_ptr<const function_decl> function;
	};
	struct unit_text { uint64_t text = 0; bool waits = false; bool declares = false; };   // declares: a name's row has said the unit
	struct declaring {
		uint32_t unit;
		uint64_t text, move;
		bool in_class;   // a class's own functions and variables
		bool constructor = false;
		uint64_t as(uint64_t id) const { return in_class ? member(id) : id; }
	};

	const row* find(uint64_t id) const { const auto it = rows_.find(id); return it == rows_.end() ? nullptr : &it->second; }

	void add(uint64_t id, const function_decl* function, const declaring& by) {
		row& r = rows_[id];
		if (r.moved == by.move) { r.twice = true; return; }
		if (r.text == by.text) { return; }   // the text ran before
		const bool other_unit = r.text != 0 && r.unit != by.unit;
		if (const auto held = r.function.lock(); other_unit && held && function && held->instance_stamp != 0 && held->instance_stamp == function->instance_stamp) { return; }   // what is there stays
		r.waits = r.text != 0 && !other_unit;
		unit_text& ran = units_[by.unit];
		ran.waits |= r.waits;
		ran.declares = true;
		r.shared |= other_unit;
		r.twice = false;
		r.text = by.text;
		r.unit = by.unit;
		r.moved = moves_ = by.move;
		r.function = function ? function->weak_from_this() : std::weak_ptr<const function_decl>();
	}
	void walk(const std::vector<declaration_ptr>& declarations, const declaring& by, string_symbolizer& symbols) {
		for (const auto& d : declarations) { if (d) { walk(*d, by, symbols); } }
	}
	void walk(declaration& d, const declaring& by, string_symbolizer& symbols) {
		const auto named = [&](auto& node) {
			if (node.name_id == UINT64_MAX) { node.name_id = symbols.intern(node.name); }
			return node.name_id;
		};
		switch (d.get_type()) {
			case node_type::function_decl: {
				auto& function = static_cast<function_decl&>(d);
				add(by.as(named(function)), &function, by);
				if (!by.in_class && !by.constructor) { rows_[function.name_id].called = true; }
				if (function.name.starts_with("_get_")) { add(by.as(symbols.intern(function.name.substr(5))), nullptr, by); }
				break;
			}
			case node_type::variable_decl: add(by.as(named(static_cast<variable_decl&>(d))), nullptr, by); break;
			case node_type::enum_decl:
				add(named(static_cast<enum_decl&>(d)), nullptr, by);
				if (by.unit & k_in_block) { add(symbols.intern(static_cast<const enum_decl&>(d).written()), nullptr, by); }   // the block spells it so
				break;
			case node_type::destructuring_decl:
				for (const auto& [name, id] : static_cast<destructuring_decl&>(d).names) { add(by.as(id), nullptr, by); }
				break;
			case node_type::namespace_decl: walk(static_cast<namespace_decl&>(d).declarations, by, symbols); break;
			case node_type::class_decl: {
				auto& cls = static_cast<class_decl&>(d);
				bool named_by_constructor = cls.method_instances;
				for (const auto& member : cls.members) {
					if (!member.declaration) { continue; }
					const bool constructor = member.declaration->get_type() == node_type::function_decl && static_cast<const function_decl&>(*member.declaration).name == cls.name;
					named_by_constructor |= constructor;
					walk(*member.declaration, {by.unit, by.text, by.move, !constructor, constructor}, symbols);
				}
				if (!named_by_constructor) { add(named(cls), nullptr, by); }
				break;
			}
			default: break;
		}
	}

	std::unordered_map<uint64_t, row> rows_;
	std::unordered_map<uint32_t, unit_text> units_;
	uint64_t texts_ = 0, moves_ = 0;
};

} // namespace jai::detail

#endif
