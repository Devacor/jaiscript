#pragma once

#ifndef __JAISCRIPT_DETAIL_PROGRAM_SLOTS_HPP__
#define __JAISCRIPT_DETAIL_PROGRAM_SLOTS_HPP__

#include "ast.hpp"
#include "body_walker.hpp"
#include "native_stack.hpp"
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace jai::detail {

	// Frame slots for a program's block-scoped declarations (a top-level loop's variable and the locals of its body, a top-level
	// block's locals), the slots a function body gets: the VM keeps them in the program frame's window, where its typed rows and cell
	// blocks take them, and the interpreter, which runs a program with no call frame, keeps reading them through the environment.
	// Program-scope declarations stay in the environment (a function reads a global at call time, a re-run, an import or the host
	// sees it there). A lambda and a parallel body take the names they read from their slots, by the lists the parser gives those of a
	// function body (lambda_expr::outer_slots, parallel_for_stmt::frame_captures); a nested function captures nothing, and its name, as
	// an enum's, is its scope's. A computed include, whose text reads the block's names, keeps every name of its statement in the
	// environment. Every read of a declared name must be a resolved read, or none is slotted. Each declaration takes a slot of its own
	// across the program, as in a function body, so what the chunk keeps per slot (a reference's declared type, a reference or cursor
	// slot) is one declaration's. Returns the program frame's slot count.
	class program_slot_pass {
	public:
		std::unordered_set<const ast_node*> slotted;   // the top-level declarations whose statements took slots
		std::unordered_set<uint64_t> names;            // the names they declare

		// a_every: a statement that could take slots counts as slotted though it declares nothing
		explicit program_slot_pass(string_symbolizer* a_symbolizer, bool a_every = false) : symbolizer_(a_symbolizer), every_(a_every) {}

		size_t run(const std::vector<declaration_ptr>& declarations) {
			for (const auto& d : declarations) {
				const statement* s = d.get();
				if (s->get_type() == node_type::statement_decl) { s = static_cast<const statement_decl*>(s)->statement.get(); }
				if (!s) continue;
				switch (s->get_type()) {
				case node_type::for_stmt: case node_type::while_stmt: case node_type::range_for_stmt: case node_type::block_stmt:
				case node_type::if_stmt: case node_type::switch_stmt: case node_type::try_stmt:
					if (slot_statement(const_cast<statement*>(s))) {
						slotted.insert(d.get());
						names.insert(declared_.begin(), declared_.end());
					}
					break;
				default:
					break;
				}
			}
			return next_slot_;
		}

	private:
		struct binding { uint64_t symbol; size_t slot; };
		std::vector<std::vector<binding>> scopes_;
		size_t next_slot_ = 0;
		bool ok_ = true;
		std::vector<identifier_expr*> reads_;
		std::vector<size_t*> decl_slots_;
		std::vector<std::vector<std::pair<uint64_t, size_t>>*> taken_;   // what the statement's lambdas and parallel bodies take
		size_t subject_slots_ = 0;   // the statement's switch subjects: slots that make no statement slotted alone
		std::unordered_set<const identifier_expr*> resolved_;
		std::unordered_set<uint64_t> declared_;
		native_stack_mark stack_;
		string_symbolizer* symbolizer_ = nullptr;
		bool every_ = false;

		bool slot_statement(statement* s) {
			const size_t first = next_slot_;
			scopes_.clear();
			ok_ = true;
			reads_.clear();
			decl_slots_.clear();
			taken_.clear();
			subject_slots_ = 0;
			resolved_.clear();
			declared_.clear();
			scopes_.emplace_back();
			stmt(s);
			if (ok_) {
				// a read of a declared name the resolution did not see (a node kind it does not walk) keeps the statement unslotted
				body_walker walker;
				walker.on_identifier = [&](identifier_expr* id) { if (declared_.count(id->symbol_id) && !resolved_.count(id)) { ok_ = false; } };
				walker.stmt(statement_ptr(s, [](statement*) {}));
			}
			if (!ok_ || (!every_ && next_slot_ == first + subject_slots_)) {
				for (identifier_expr* id : reads_) { id->binding.slot_index = SIZE_MAX; }
				for (size_t* slot : decl_slots_) { *slot = SIZE_MAX; }
				for (auto* names : taken_) { names->clear(); }
				next_slot_ = first;
				return false;
			}
			return true;
		}

		void declare(uint64_t symbol, size_t& slot) {
			slot = next_slot_++;
			scopes_.back().push_back(binding{ symbol, slot });
			declared_.insert(symbol);
			decl_slots_.push_back(&slot);
		}
		// a function's or an enum's name: the environment holds it, and it hides a slot's
		void declare_unslotted(uint64_t symbol) { scopes_.back().push_back(binding{ symbol, SIZE_MAX }); }

		size_t slot_of(uint64_t symbol) const {
			for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
				for (auto b = scope->rbegin(); b != scope->rend(); ++b) { if (b->symbol == symbol) return b->slot; }
			}
			return SIZE_MAX;
		}

		void read(identifier_expr* id) {
			resolved_.insert(id);
			if (id->binding.global_qualified) return;
			id->binding.slot_index = slot_of(id->symbol_id);
			reads_.push_back(id);
		}

		// The names `body` takes from the statement's scopes, with their slots. Its capture-list initializers are the statement's reads
		void take(lambda_expr& body, std::vector<std::pair<uint64_t, size_t>>& taken) {
			if (!symbolizer_) { ok_ = false; return; }
			taken.clear();
			taken_.push_back(&taken);
			std::unordered_map<uint64_t, bool> listed;   // by name: an init-capture, the body's own variable
			for (auto& cap : body.captures) {
				const uint64_t id = cap.symbol_id != UINT64_MAX ? cap.symbol_id : symbolizer_->intern(cap.name);
				listed.emplace(id, cap.initializer != nullptr);
				if (cap.initializer) { expr(cap.initializer.get()); continue; }
				cap.outer_slot = slot_of(id);
				decl_slots_.push_back(&cap.outer_slot);
			}
			for (uint64_t id : free_names_of(body, symbolizer_).names) {
				const size_t slot = slot_of(id);
				const auto capture = listed.find(id);
				if (slot == SIZE_MAX || (capture != listed.end() && capture->second)) { continue; }
				if (capture == listed.end() && body.default_capture == lambda_expr::capture_default::none) { ok_ = false; }   // an unlisted name in a warn_mode region: the environment's run-time error
				taken.emplace_back(id, slot);
			}
		}

		void block(const std::vector<declaration_ptr>& body) {
			scopes_.emplace_back();
			for (const auto& d : body) { stmt(d.get()); }
			scopes_.pop_back();
		}

		void stmt(statement* s) {
			if (!s || !ok_) return;
			if (stack_.low()) { ok_ = false; return; }   // unslotted is always correct
			switch (s->get_type()) {
			case node_type::expression_stmt: expr(static_cast<expression_stmt*>(s)->expression.get()); return;
			case node_type::expression_decl: expr(static_cast<expression_decl*>(s)->expression.get()); return;
			case node_type::statement_decl: stmt(static_cast<statement_decl*>(s)->statement.get()); return;
			case node_type::block_stmt: block(static_cast<block_stmt*>(s)->declarations); return;
			case node_type::if_stmt: {
				auto* i = static_cast<if_stmt*>(s);
				expr(i->condition.get());
				scopes_.emplace_back(); stmt(i->then_statement.get()); scopes_.pop_back();
				scopes_.emplace_back(); stmt(i->else_statement.get()); scopes_.pop_back();
				return;
			}
			case node_type::while_stmt: {
				auto* w = static_cast<while_stmt*>(s);
				expr(w->condition.get());
				scopes_.emplace_back(); stmt(w->body.get()); scopes_.pop_back();
				return;
			}
			case node_type::for_stmt: {
				auto* f = static_cast<for_stmt*>(s);
				scopes_.emplace_back();
				stmt(f->initializer.get());
				expr(f->condition.get());
				expr(f->update.get());
				scopes_.emplace_back(); stmt(f->body.get()); scopes_.pop_back();
				scopes_.pop_back();
				return;
			}
			case node_type::range_for_stmt: {
				auto* r = static_cast<range_for_stmt*>(s);
				if (r->variable_name_id == UINT64_MAX) { ok_ = false; return; }
				expr(r->container.get());
				scopes_.emplace_back();
				declare(r->variable_name_id, r->variable_slot_index);
				scopes_.emplace_back(); stmt(r->body.get()); scopes_.pop_back();
				scopes_.pop_back();
				return;
			}
			case node_type::switch_stmt: {
				auto* sw = static_cast<switch_stmt*>(s);
				expr(sw->condition.get());
				if (switch_subject_temporary(*sw->condition)) {
					sw->subject_slot = next_slot_++;
					decl_slots_.push_back(&sw->subject_slot);
					++subject_slots_;
				}
				for (const auto& c : sw->cases) {
					expr(c->value.get());
					scopes_.emplace_back();
					for (const auto& b : c->body) { stmt(b.get()); }
					scopes_.pop_back();
				}
				if (sw->default_case) {
					scopes_.emplace_back();
					for (const auto& b : sw->default_case->body) { stmt(b.get()); }
					scopes_.pop_back();
				}
				return;
			}
			case node_type::try_stmt: {
				auto* t = static_cast<try_stmt*>(s);
				scopes_.emplace_back(); stmt(t->try_block.get()); scopes_.pop_back();
				scopes_.emplace_back();
				if (t->catch_var_id != UINT64_MAX) { declare(t->catch_var_id, t->catch_slot_index); }
				stmt(t->catch_block.get());
				scopes_.pop_back();
				return;
			}
			case node_type::return_stmt: expr(static_cast<return_stmt*>(s)->value.get()); return;
			case node_type::break_stmt: case node_type::continue_stmt: case node_type::fallthrough_stmt: return;
			case node_type::variable_decl: {
				auto* v = static_cast<variable_decl*>(s);
				if (v->is_static || v->is_inline || v->name_id == UINT64_MAX) { ok_ = false; return; }
				expr(v->initializer.get());   // the initializer reads the names outside the declaration
				declare(v->name_id, v->slot_index);
				return;
			}
			case node_type::destructuring_decl: {
				auto* d = static_cast<destructuring_decl*>(s);
				expr(d->initializer.get());
				d->slot_indices.resize(d->names.size(), SIZE_MAX);
				for (size_t i = 0; i < d->names.size(); ++i) { declare(d->names[i].second, d->slot_indices[i]); }
				return;
			}
			case node_type::parallel_for_stmt: {
				auto* p = static_cast<parallel_for_stmt*>(s);
				expr(p->container.get());
				for (const auto& c : p->extra_containers) { expr(c.get()); }
				lambda_expr body(p->location);   // its free names are what the region reads by name
				body.default_capture = lambda_expr::capture_default::by_reference;
				body.body = p->body;
				take(body, p->frame_captures);
				body_walker region;
				region.on_identifier = [&](identifier_expr* id) { resolved_.insert(id); };
				region.stmt(p->body);
				return;
			}
			case node_type::function_decl: declare_unslotted(static_cast<const function_decl*>(s)->name_id); return;
			case node_type::enum_decl: declare_unslotted(static_cast<const enum_decl*>(s)->name_id); return;
			case node_type::extern_decl: return;
			case node_type::import_decl: expr(static_cast<import_decl*>(s)->path_expr.get()); return;
			default:
				ok_ = false;
				return;
			}
		}

		void expr(expression* e) {
			if (!e || !ok_) return;
			if (stack_.low()) { ok_ = false; return; }
			switch (e->get_type()) {
			case node_type::literal_expr: return;
			case node_type::identifier_expr: read(static_cast<identifier_expr*>(e)); return;
			case node_type::binary_expr: { auto* b = static_cast<binary_expr*>(e); expr(b->left.get()); expr(b->right.get()); return; }
			case node_type::unary_expr: expr(static_cast<unary_expr*>(e)->operand.get()); return;
			case node_type::call_expr: { auto* c = static_cast<call_expr*>(e); expr(c->callee.get()); for (const auto& a : c->arguments) { expr(a.get()); } return; }
			case node_type::member_expr: expr(static_cast<member_expr*>(e)->object.get()); return;
			case node_type::assignment_expr: { auto* a = static_cast<assignment_expr*>(e); expr(a->target.get()); expr(a->value.get()); return; }
			case node_type::ternary_expr: { auto* t = static_cast<ternary_expr*>(e); expr(t->condition.get()); expr(t->then_expression.get()); expr(t->else_expression.get()); return; }
			case node_type::array_literal_expr: for (const auto& el : static_cast<array_literal_expr*>(e)->elements) { expr(el.get()); } return;
			case node_type::map_literal_expr: for (const auto& kv : static_cast<map_literal_expr*>(e)->entries) { expr(kv.first.get()); expr(kv.second.get()); } return;
			case node_type::new_expr: for (const auto& a : static_cast<new_expr*>(e)->arguments) { expr(a.get()); } return;
			case node_type::throw_expr: expr(static_cast<throw_expr*>(e)->value.get()); return;
			case node_type::cast_expr: expr(static_cast<cast_expr*>(e)->operand.get()); return;
			case node_type::lambda_expr: { auto* l = static_cast<lambda_expr*>(e); take(*l, l->outer_slots); return; }
			case node_type::import_expr: for (const auto& p : static_cast<import_expr*>(e)->path_exprs) { expr(p.get()); } return;
			default: ok_ = false; return;   // this/super, a yield or an include
			}
		}
	};

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_PROGRAM_SLOTS_HPP__
