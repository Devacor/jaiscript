#pragma once

#ifndef __JAISCRIPT_DETAIL_OPERAND_PLACE_HPP__
#define __JAISCRIPT_DETAIL_OPERAND_PLACE_HPP__

// The right operand of an operation a class's operator answers binds as a call's argument does (docs/site/guide/04-operators.html): where the operator
// writes through the T& it takes it by, that is the place the operand names. The engine keeps the names of such operators (declared_names::operand);
// under any other name an operand is its value, as the arithmetic of a number reads it

#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/ref_param_writes.hpp>

namespace jai {
class engine;
}

namespace jai::detail {

// Whether the right operand of a binary operation or the value of a compound assignment is read with the place it names. A class declared later
// may bring the operator (declared_names::k_operands moves)
bool binds_operand(engine& eng, const expression& operation);

// Whether the operand is a name or evaluates to a place (an element, a T& result) and an operator of the name takes a T& of a class, which binds it as a
// method's does. A field of a class or a handle is taken as the object it holds, one declared var as its place
bool operand_is_argument(engine& eng, const expression& operation);
// Such an operand as the operator's own call takes it: an element and a call's result read as an argument is, by reference, and a field and an arm of a
// conditional (picked), which have no name for the call to bind by, read as references
expression_ptr class_operand(engine& eng, const expression_ptr& operand, bool picked = false);

// The operand as a call's argument reads it: the chain it is, copied, each link read for its place
expression_ptr argument_read(const expression_ptr& operand);

// What a parameter's writes are asked with: resolver's functions, and the engine's operators for the operands
ref_write_resolver operand_writes(engine& eng, ref_write_resolver resolver = nullptr);

// Notes which methods of a class are operators that take their operand by a T& of a class, and which write through theirs
void note_operand_writers(engine& eng, const std::vector<const function_decl*>& methods);

// The operand read with the place it names, the operand itself untouched (cast_expr::placed), each arm of a conditional on its own; one that names
// none is held as the temporary it is. Null for a literal, `this` and an operand read so already
expression_ptr operand_place(engine& eng, const expression_ptr& operand);
bool placed_operand(const expression* e);

} // namespace jai::detail

#endif
