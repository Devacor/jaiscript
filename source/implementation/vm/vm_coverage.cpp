// The execution-coverage census (vm/coverage.hpp): a diagnostic build's counters, the static classification of each
// chunk when it first runs, and the report. Nothing here exists without JAISCRIPT_VM_COVERAGE.
#ifdef JAISCRIPT_VM_COVERAGE

#include <jaiscript/vm/vm_backend.hpp>
#include <jaiscript/vm/coverage.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/core/script_class.hpp>
#include <jaiscript/detail/cast_kernel.hpp>
#include <algorithm>
#include <cstdio>
#include <map>
#include <sstream>
#include <tuple>

namespace jai::vm {

namespace {

	enum class fam : uint8_t {
		call, method, builtin, ret, member, element, string, alloc, arith, compare, move, loop, scope, decl,
		other, count
	};

	const char* fam_name(fam f) {
		switch (f) {
		case fam::call: return "call: function (probe, call, guard, temp)";
		case fam::method: return "call: method";
		case fam::builtin: return "call: builtin method (container/string)";
		case fam::ret: return "return / frame exit";
		case fam::member: return "member access";
		case fam::element: return "element access / iteration";
		case fam::string: return "string concatenation";
		case fam::alloc: return "allocation (new, literal, closure)";
		case fam::arith: return "untyped arithmetic / math / cast";
		case fam::compare: return "untyped compare / branch";
		case fam::move: return "untyped load / store / declaration";
		case fam::loop: return "loop control (back edge, counted for)";
		case fam::scope: return "scope / try / throw / yield";
		case fam::decl: return "program declarations";
		default: return "other";
		}
	}

	fam family_of(opcode o) {
		switch (o) {
		case opcode::op_call: case opcode::op_probe_callee: case opcode::op_regex_constant: case opcode::op_call_from_scratch: case opcode::op_sleep: case opcode::op_format_call: case opcode::op_call_temp:
		case opcode::op_capture_arg: return fam::call;
		case opcode::op_call_method: case opcode::op_probe_member: case opcode::op_class_operator: return fam::method;
		case opcode::op_call_builtin: return fam::builtin;
		case opcode::op_return: case opcode::op_return_convert: case opcode::op_implicit_return:
		case opcode::op_halt: case opcode::op_ref_return_bind: case opcode::op_ref_return_lvalue:
			return fam::ret;
		case opcode::op_get_member: case opcode::op_get_member_path: case opcode::op_get_static: case opcode::op_set_member: case opcode::op_set_static: case opcode::op_member_compound:
		case opcode::op_this: case opcode::op_super:
		case opcode::op_from_this: case opcode::op_null_guard:
			return fam::member;
		case opcode::op_index: case opcode::op_vec_words: case opcode::op_index_store: case opcode::op_index_compound_fused:
		case opcode::op_iter_init: case opcode::op_iter_next:
		case opcode::op_iter_pop: case opcode::op_iter_entry: case opcode::op_destructure: case opcode::op_parallel_element: case opcode::op_deref_top:
			return fam::element;
		case opcode::op_concat_pending: case opcode::op_concat_store: case opcode::op_text_append: return fam::string;
		case opcode::op_new: case opcode::op_array: case opcode::op_map: case opcode::op_literal_piece: case opcode::op_closure: return fam::alloc;
		case opcode::op_binary: case opcode::op_unary: case opcode::op_math: case opcode::op_compound_store: case opcode::op_incdec: case opcode::op_cast: case opcode::op_to_bool: case opcode::op_case_eq:
		return fam::arith;
		case opcode::op_jump: case opcode::op_jump_if_false: case opcode::op_jump_if_true: case opcode::op_switch_table:
		return fam::compare;
		case opcode::op_const: case opcode::op_const_folded: case opcode::op_null: case opcode::op_true: case opcode::op_false: case opcode::op_pop: case opcode::op_dup: case opcode::op_load:
		case opcode::op_store: case opcode::op_decl_var: case opcode::op_decl_ref_ident: case opcode::op_decl_ref_value: case opcode::op_decl_ref_path: case opcode::op_decl_keep:
		case opcode::op_decl_share: case opcode::op_bind_captures: case opcode::op_ref_target_store: case opcode::op_fresh_cell:
			return fam::move;
		case opcode::op_loop_back: case opcode::op_parallel_advance: return fam::loop;
		case opcode::op_scope_push: case opcode::op_scope_pop: case opcode::op_scope_pop_n: case opcode::op_kill_slot: case opcode::op_try_push: case opcode::op_try_types: case opcode::op_try_pop: case opcode::op_catch_end:
		case opcode::op_throw: case opcode::op_yield:
			return fam::scope;
		case opcode::op_ctor_base: case opcode::op_ctor_delegate: case opcode::op_ctor_done: case opcode::op_ctor_again: case opcode::op_ctor_literals: case opcode::op_ctor_scope:
		case opcode::op_func_decl: case opcode::op_class_decl: case opcode::op_namespace_decl: case opcode::op_enum_decl: case opcode::op_extern_decl: case opcode::op_field_init:
		case opcode::op_include: case opcode::op_import: case opcode::op_parallel_for: case opcode::op_error: case opcode::op_const_guard:
			return fam::decl;
		default: return fam::other;
		}
	}


	std::string sym_name(const chunk& c, const string_symbolizer* sym, uint32_t idx) {
		if (!sym || idx >= c.symbols.size()) return {};
		return std::string(sym->get_string(c.symbols[idx]));
	}

	std::string node_name(const chunk& c, uint32_t node) {
		if (node >= c.nodes.size() || !c.nodes[node]) return {};
		const ast_node* n = c.nodes[node].get();
		switch (n->get_type()) {
		case node_type::member_expr: return std::string(static_cast<const member_expr*>(n)->member);
		case node_type::variable_decl: return std::string(static_cast<const variable_decl*>(n)->name);
		case node_type::new_expr: return "new";
		default: return {};
		}
	}

	uint32_t call_site_of(const vm_instruction& ins) {
		switch (ins.op) {
		case opcode::op_probe_callee: case opcode::op_regex_constant: return ins.a;
		case opcode::op_call_from_scratch: case opcode::op_sleep: case opcode::op_format_call: case opcode::op_call_method: case opcode::op_call_builtin: case opcode::op_call: return ins.b;
		case opcode::op_probe_member: return ins.a;
		default: return k_invalid_u32;
		}
	}

	// the instruction's name in a reason's detail: its opcode and the name it touches (a callee, a member, a variable)
	std::string instruction_detail(const chunk& c, const string_symbolizer* sym, uint32_t ip) {
		if (ip >= c.code.size()) return "?";
		const vm_instruction& ins = c.code[ip];
		std::string out(opcode_name(ins.op));
		std::string name;
		const uint32_t site = call_site_of(ins);
		if (site != k_invalid_u32 && site < c.call_sites.size()) {
			const call_site& cs = c.call_sites[site];
			if (cs.member_node != k_invalid_u32) name = node_name(c, cs.member_node);
			else if (cs.callee.symbol != k_invalid_u32) name = sym_name(c, sym, cs.callee.symbol);
		} else {
			switch (ins.op) {
			case opcode::op_get_member: case opcode::op_get_member_path: case opcode::op_get_static: case opcode::op_set_member: case opcode::op_set_static: case opcode::op_member_compound:
			case opcode::op_decl_var: case opcode::op_decl_ref_ident: case opcode::op_decl_ref_value:
			case opcode::op_new: case opcode::op_cast:
				name = node_name(c, ins.a); break;
			case opcode::op_load: name = sym_name(c, sym, ins.b); break;
			case opcode::op_store: case opcode::op_compound_store: case opcode::op_incdec: name = sym_name(c, sym, ins.a); break;
			default: break;
			}
		}
		if (!name.empty()) { out += " "; out += name; }
		return out;
	}

	coverage_chunk classify(const chunk& c, const string_symbolizer* sym) {
		coverage_chunk r;
		r.name = c.function_name.empty() ? "<top level>" : c.function_name;
		r.identity = c.code.data();
		r.size = c.code.size();
		const size_t n = c.code.size();
		r.general.assign(n, 0); r.line.assign(n, 0); r.file.assign(n, 0); r.op.resize(n);
#ifdef JAISCRIPT_VM_COVERAGE_TIMING
		r.cycles.assign(n, 0);
#endif
		r.files.push_back("");
		for (size_t ip = 0; ip < n; ++ip) {
			r.op[ip] = static_cast<uint16_t>(c.code[ip].op);
			const ast_node* st = ip < c.stmt_nodes.size() ? c.stmt_nodes[ip] : nullptr;
			if (st) {
				r.line[ip] = static_cast<uint32_t>(st->location.line);
				std::string f = st->location.filename;
				const size_t cut = f.find_last_of("/\\");
				if (cut != std::string::npos) f = f.substr(cut + 1);
				auto it = std::find(r.files.begin(), r.files.end(), f);
				if (it == r.files.end()) { r.files.push_back(f); it = r.files.end() - 1; }
				r.file[ip] = static_cast<uint16_t>(it - r.files.begin());
			}
		}
		for (uint32_t ip = 0; ip < n; ++ip) {
			switch (family_of(c.code[ip].op)) {
			case fam::member: case fam::method: case fam::builtin: case fam::arith: case fam::compare: case fam::string: case fam::call: {
				std::string d = instruction_detail(c, sym, ip);
				r.details.emplace(ip, std::move(d));
				break;
			}
			default: break;
			}
		}
		return r;
	}

	void zero_row(coverage_chunk& r) {
		std::fill(r.general.begin(), r.general.end(), 0);
		r.receivers.clear();
		r.operands.clear();
#ifdef JAISCRIPT_VM_COVERAGE_TIMING
		std::fill(r.cycles.begin(), r.cycles.end(), 0);
		r.inclusive_cycles = 0;
		r.entries = 0;
#endif
	}

} // namespace

coverage_chunk& coverage_tables::bind(const chunk& c, const string_symbolizer* symbolizer) {
	auto it = chunks.find(&c);
	if (it != chunks.end() && (it->second.identity != static_cast<const void*>(c.code.data()) || it->second.size != c.code.size())) {
#ifdef JAISCRIPT_VM_COVERAGE_TIMING
		if (timed_row == &it->second) { timed_row = nullptr; }
#endif
		census::clear_position();
		retired.push_back(std::move(it->second));
		chunks.erase(it);
		it = chunks.end();
	}
	if (it == chunks.end()) { it = chunks.emplace(&c, classify(c, symbolizer)).first; }
	last = &c;
	last_row = &it->second;
	return it->second;
}

void coverage_tables::reset() {
	for (auto& [k, r] : chunks) { zero_row(r); }
	census::clear_position();
	retired.clear();
#ifdef JAISCRIPT_VM_COVERAGE_TIMING
	timed_row = nullptr;
#endif
}

namespace {
	// the copy census's position: the instruction about to run, its row and source line
	void census_position(opcode op, const coverage_chunk& row, size_t ip) {
		const char* file = ip < row.file.size() && row.file[ip] < row.files.size() ? row.files[row.file[ip]].c_str() : "";
		census::set_position(static_cast<uint16_t>(op), &row, static_cast<uint32_t>(ip), row.name.c_str(), file, ip < row.line.size() ? row.line[ip] : 0);
	}
}

coverage_chunk& vm_backend::coverage_row(const chunk& c) {
	coverage_tables& t = *coverage_;
	if (t.last == &c && t.last_row->identity == static_cast<const void*>(c.code.data()) && t.last_row->size == c.code.size()) return *t.last_row;
	return t.bind(c, symbolizer_);
}

void vm_backend::coverage_general(frame& f) {
#ifdef JAISCRIPT_VM_COVERAGE_TIMING
	coverage_->charge(coverage_clock());
	coverage_->timed_row = nullptr;
	struct restart_clock { coverage_tables& t; ~restart_clock() { t.timed_since = coverage_clock(); } } restart{*coverage_};
#endif
	coverage_chunk& row = coverage_row(*f.code);
	if (f.ip >= row.general.size()) return;
#ifdef JAISCRIPT_VM_COVERAGE_TIMING
	coverage_->timed_row = &row;
	coverage_->timed_ip = f.ip;
#endif
	++row.general[f.ip];
	const opcode op = f.code->code[f.ip].op;
	census_position(op, row, f.ip);
	switch (family_of(op)) {
	case fam::member: case fam::method: case fam::builtin: case fam::arith: case fam::compare: case fam::string:
		coverage_observe(f, f.code->code[f.ip], row);
		break;
	default: break;
	}
}

#ifdef JAISCRIPT_VM_COVERAGE_TIMING
void vm_backend::coverage_frame_exit(const frame& f) {
	if (!f.code || !f.timed_entry) return;
	coverage_chunk& row = coverage_row(*f.code);
	row.inclusive_cycles += coverage_clock() - f.timed_entry;
	++row.entries;
}
#endif

namespace {
	const script_value* deref_view(const script_value* v, script_value& tmp) {
		if (!v) return nullptr;
		if (v->raw_storage_index() == script_value::TYPEID_REFERENCE) { tmp = v->deref(); return &tmp; }
		return v;
	}
	unsigned receiver_kind(const script_value& v, const class_definition*& cd) {
		cd = nullptr;
		switch (v.raw_storage_index()) {
		case script_value::TYPEID_OBJECT: {
			cd = detail::cast_dynamic_class(v);
			if (cd && cd->is_script_class()) return k_cov_recv_instance;
			return k_cov_recv_host;
		}
		case script_value::TYPEID_CPP_BOUND: return k_cov_recv_host;
		case script_value::TYPEID_ARRAY: return k_cov_recv_array;
		case script_value::TYPEID_MAP: return k_cov_recv_map;
		case script_value::TYPEID_STRING: case script_value::TYPEID_UTF8_STRING: case script_value::TYPEID_CHAR: return k_cov_recv_string;
		case script_value::TYPEID_NULL: return k_cov_recv_null;
		default: return k_cov_recv_other;
		}
	}
	unsigned operand_kind(const script_value* v) {
		if (!v) return k_cov_opnd_unknown;
		switch (v->raw_storage_index()) {
		case script_value::TYPEID_INT: return k_cov_opnd_int;
		case script_value::TYPEID_FLOAT: return k_cov_opnd_float;
		case script_value::TYPEID_BOOL: return k_cov_opnd_bool;
		case script_value::TYPEID_CHAR: case script_value::TYPEID_STRING: case script_value::TYPEID_UTF8_STRING: return k_cov_opnd_string;
		case script_value::TYPEID_OBJECT: case script_value::TYPEID_CPP_BOUND: return k_cov_opnd_object;
		case script_value::TYPEID_ARRAY: case script_value::TYPEID_MAP: return k_cov_opnd_container;
		default: return k_cov_opnd_unknown;
		}
	}
	unsigned combine_kinds(unsigned a, unsigned b) {
		if (a == k_cov_opnd_string || b == k_cov_opnd_string) return k_cov_opnd_string;
		if (a == k_cov_opnd_object || b == k_cov_opnd_object) return k_cov_opnd_object;
		if (a == k_cov_opnd_container || b == k_cov_opnd_container) return k_cov_opnd_container;
		if (a == k_cov_opnd_unknown || b == k_cov_opnd_unknown) return a == k_cov_opnd_unknown ? b : a;
		if (a == b) return a;
		if ((a == k_cov_opnd_int && b == k_cov_opnd_float) || (a == k_cov_opnd_float && b == k_cov_opnd_int)) return k_cov_opnd_mixed;
		return k_cov_opnd_mixed;
	}
}

void vm_backend::coverage_observe(frame& f, const vm_instruction& ins, coverage_chunk& row) {
	const chunk& c = *f.code;
	const size_t depth = stack_.count;
	auto stack_at = [&](size_t from_top) -> const script_value* { return from_top < depth ? &stack_.slots[depth - 1 - from_top] : nullptr; };
	auto slot_at = [&](uint32_t slot) -> const script_value* { return slot == k_invalid_u32 ? nullptr : frame_slot(static_cast<const frame&>(f), slot); };
	script_value tmp{std::monostate{}, nullptr}, tmp2{std::monostate{}, nullptr};
	const script_value* recv = nullptr;
	bool member = true;
	switch (ins.op) {
	case opcode::op_get_member: recv = ins.b == k_get_member_this ? current_this(f) : ins.b ? slot_at(ins.b - 1) : stack_at(0); break;
	case opcode::op_get_member_path: if (ins.b < c.member_path_protos.size()) { recv = c.member_path_protos[ins.b].root_slot != k_invalid_u32 ? slot_at(c.member_path_protos[ins.b].root_slot) : stack_at(0); } break;
	case opcode::op_set_member: case opcode::op_probe_member: recv = stack_at(0); break;
	case opcode::op_member_compound: recv = stack_at(2); break;
	case opcode::op_call_method: recv = stack_at(ins.a); break;
	case opcode::op_call_builtin: recv = stack_at(ins.a); break;
	default: member = false; break;
	}
	if (member) {
		recv = deref_view(recv, tmp);
		if (!recv) return;
		const class_definition* cd = nullptr;
		const unsigned k = receiver_kind(*recv, cd);
		auto& rr = row.receivers[static_cast<uint32_t>(f.ip)];
		++rr.kinds[k];
		if (cd) {
			bool found = false;
			for (auto& [p, n] : rr.classes) { if (p == cd) { ++n; found = true; break; } }
			if (!found && rr.classes.size() < 8) rr.classes.emplace_back(cd, 1);
		}
		return;
	}
	const script_value* l = nullptr; const script_value* r = nullptr;
	bool binary = true;
	switch (ins.op) {
	case opcode::op_binary: l = stack_at(1); r = stack_at(0); break;
	case opcode::op_class_operator: l = stack_at(ins.a); r = stack_at(0); break;
	case opcode::op_unary: l = stack_at(0); r = l; break;
	case opcode::op_compound_store: l = stack_at(0); r = l; break;
	default: binary = false; break;
	}
	if (!binary) return;
	l = deref_view(l, tmp); r = deref_view(r, tmp2);
	const unsigned k = combine_kinds(operand_kind(l), operand_kind(r));
	++row.operands[static_cast<uint32_t>(f.ip)][k];
}

namespace {
	std::string pct(uint64_t part, uint64_t whole) {
		char b[32];
		std::snprintf(b, sizeof b, "%5.1f%%", whole ? 100.0 * static_cast<double>(part) / static_cast<double>(whole) : 0.0);
		return b;
	}
	std::string num(uint64_t v) {
		char b[32];
		if (v >= 10000000ull) std::snprintf(b, sizeof b, "%.2fM", static_cast<double>(v) / 1e6);
		else std::snprintf(b, sizeof b, "%llu", static_cast<unsigned long long>(v));
		return b;
	}
	std::string pad(std::string s, size_t w) { if (s.size() < w) s.append(w - s.size(), ' '); return s; }
	std::string lpad(std::string s, size_t w) { if (s.size() < w) s.insert(0, w - s.size(), ' '); return s; }
	std::string instruction_detail_row(const coverage_chunk& r, size_t ip) {
		auto it = r.details.find(static_cast<uint32_t>(ip));
		return it != r.details.end() ? it->second : std::string(opcode_name(static_cast<opcode>(r.op[ip])));
	}
	std::string where(const coverage_chunk& r, uint16_t file, uint32_t line) {
		const std::string& f = file < r.files.size() ? r.files[file] : r.files.front();
		return r.name + " " + (f.empty() ? std::string() : f + ":") + "L" + std::to_string(line);
	}
	std::string class_shape(const class_definition* cd) {
		if (!cd) return "?";
		if (!cd->is_script_class()) return "host class";
		if (cd->flat_value_semantics()) return cd->handle_bearing_slots().empty() ? "flat scalar record" : "value class (strings / containers)";
		return "class with var / auto / handle fields";
	}
	std::vector<const coverage_chunk*> all_rows(const std::vector<std::shared_ptr<coverage_tables>>& tables) {
		std::vector<const coverage_chunk*> rows;
		for (const auto& t : tables) {
			if (!t) continue;
			for (const auto& [k, r] : t->chunks) rows.push_back(&r);
			for (const auto& r : t->retired) rows.push_back(&r);
		}
		return rows;
	}
}

void coverage_summary(const std::vector<std::shared_ptr<coverage_tables>>& tables, vm_coverage_totals& out) {
	out = vm_coverage_totals{};
	uint64_t families[static_cast<size_t>(fam::count)] = {};
	for (const coverage_chunk* rp : all_rows(tables)) {
		const coverage_chunk& r = *rp;
		for (size_t ip = 0; ip < r.general.size(); ++ip) {
			const uint64_t n = r.general[ip];
			if (!n) continue;
			const opcode op = static_cast<opcode>(r.op[ip]);
			out.operations += n;
			families[static_cast<size_t>(family_of(op))] += n;
		}
	}
	for (size_t k = 0; k < static_cast<size_t>(fam::count); ++k) { if (families[k]) out.families.emplace_back(fam_name(static_cast<fam>(k)), families[k]); }
	std::stable_sort(out.families.begin(), out.families.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
}

namespace {
	// every opcode that ran; a timing build adds each one's own clock and the script functions'
	void opcode_tables(std::ostringstream& o, const std::vector<const coverage_chunk*>& rows, uint64_t total, size_t top) {
		struct op_row { uint64_t general = 0, cycles = 0; };
		std::vector<op_row> ops(k_opcode_space);
		for (const coverage_chunk* rp : rows) {
			for (size_t ip = 0; ip < rp->general.size(); ++ip) {
				op_row& e = ops[rp->op[ip] < k_opcode_space ? rp->op[ip] : 0];
				e.general += rp->general[ip];
#ifdef JAISCRIPT_VM_COVERAGE_TIMING
				e.cycles += rp->cycles[ip];
#endif
			}
		}
		std::vector<std::pair<uint64_t, size_t>> ranked;
		for (size_t k = 0; k < ops.size(); ++k) if (ops[k].general) ranked.emplace_back(ops[k].general, k);
		std::sort(ranked.rbegin(), ranked.rend());
#ifdef JAISCRIPT_VM_COVERAGE_TIMING
		uint64_t all_cycles = 0;
		for (const op_row& e : ops) all_cycles += e.cycles;
		o << "\n-- instructions by opcode (executions | share | own clock | share | clock per execution)\n";
#else
		o << "\n-- instructions by opcode (executions | share)\n";
#endif
		for (const auto& [n, k] : ranked) {
			const op_row& e = ops[k];
			o << "  " << pad(std::string(opcode_name(static_cast<opcode>(k))), 28) << lpad(num(e.general), 14) << "  " << pct(n, total);
#ifdef JAISCRIPT_VM_COVERAGE_TIMING
			o << "  " << lpad(num(e.cycles), 16) << "  " << pct(e.cycles, all_cycles) << "  " << (e.general ? e.cycles / e.general : 0);
#endif
			o << "\n";
		}
#ifdef JAISCRIPT_VM_COVERAGE_TIMING
		struct fn_row { std::string name; uint64_t exclusive = 0, ops = 0, inclusive = 0, entries = 0; std::map<uint32_t, uint64_t> lines; };
		std::map<std::string, fn_row> fns;
		for (const coverage_chunk* rp : rows) {
			std::string file = rp->files.empty() ? std::string() : rp->files.front();
			if (const size_t cut = file.find_last_of("/\\"); cut != std::string::npos) file = file.substr(cut + 1);
			fn_row& fr = fns[rp->name + "\t" + file];
			fr.name = (rp->name.empty() ? std::string("<top level>") : rp->name) + (file.empty() ? std::string() : "  " + file);
			fr.inclusive += rp->inclusive_cycles;
			fr.entries += rp->entries;
			for (size_t ip = 0; ip < rp->cycles.size(); ++ip) {
				fr.exclusive += rp->cycles[ip];
				fr.ops += rp->general[ip];
				if (rp->cycles[ip]) fr.lines[rp->line[ip]] += rp->cycles[ip];
			}
		}
		std::vector<const fn_row*> by_time;
		for (const auto& [k, fr] : fns) if (fr.exclusive) by_time.push_back(&fr);
		std::sort(by_time.begin(), by_time.end(), [](const fn_row* a, const fn_row* b) { return a->exclusive > b->exclusive; });
		o << "\n-- script functions by own clock (exclusive: its instructions, callees' excluded, the call and return machinery included; inclusive: frame entry to exit, a recursive activation counted again)\n";
		o << "  " << pad("function", 52) << lpad("exclusive", 16) << "        " << lpad("operations", 14) << lpad("inclusive", 16) << lpad("entries", 12) << "\n";
		for (size_t i = 0; i < by_time.size() && i < top; ++i) {
			const fn_row& fr = *by_time[i];
			o << "  " << pad(fr.name, 52) << lpad(num(fr.exclusive), 16) << "  " << pct(fr.exclusive, all_cycles) << lpad(num(fr.ops), 14) << lpad(num(fr.inclusive), 16) << lpad(num(fr.entries), 12) << "\n";
			std::vector<std::pair<uint64_t, uint32_t>> lines;
			for (const auto& [line, c] : fr.lines) lines.emplace_back(c, line);
			std::sort(lines.rbegin(), lines.rend());
			o << "      hot lines:";
			for (size_t l = 0; l < lines.size() && l < 6; ++l) o << " L" << lines[l].second << " " << pct(lines[l].first, fr.exclusive);
			o << "\n";
		}
#else
		(void)top;
#endif
	}
}

std::string coverage_report(const std::vector<std::shared_ptr<coverage_tables>>& tables, size_t top) {
	const std::vector<const coverage_chunk*> rows = all_rows(tables);
	uint64_t total = 0;
	uint64_t families[static_cast<size_t>(fam::count)] = {};
	std::map<std::string, uint64_t> fam_sites[static_cast<size_t>(fam::count)];
	uint64_t recv_kinds[8] = {};
	std::map<std::string, uint64_t> recv_classes;   // "Class (shape)" -> ops
	std::map<std::string, uint64_t> recv_shapes;
	std::map<std::string, uint64_t> recv_sites;
	uint64_t opnd[8] = {};
	std::map<std::string, uint64_t> scalar_sites, string_sites;
	std::map<std::string, uint64_t> general_calls;   // calls, by callee
	uint64_t general_call_count = 0;
	for (const coverage_chunk* rp : rows) {
		const coverage_chunk& r = *rp;
		for (size_t ip = 0; ip < r.general.size(); ++ip) {
			const opcode op = static_cast<opcode>(r.op[ip]);
			if (!r.general[ip]) continue;
			const uint64_t n = r.general[ip];
			const fam f = family_of(op);
			total += n;
			families[static_cast<size_t>(f)] += n;
			const std::string at = where(r, r.file[ip], r.line[ip]) + "  " + instruction_detail_row(r, ip);
			fam_sites[static_cast<size_t>(f)][at] += n;
			if (op == opcode::op_call_from_scratch || op == opcode::op_call || op == opcode::op_call_method) {
				general_call_count += n;
				std::string d = instruction_detail_row(r, ip);
				const size_t sp = d.find(' ');
				general_calls[sp == std::string::npos ? d : d.substr(sp + 1)] += n;
			}
			auto ri = r.receivers.find(static_cast<uint32_t>(ip));
			if (ri != r.receivers.end()) {
				for (int k = 0; k < 8; ++k) recv_kinds[k] += ri->second.kinds[k];
				for (const auto& [cd, cnt] : ri->second.classes) {
					if (!cd || !cd->is_script_class()) continue;
					const std::string shape = class_shape(cd);
					recv_classes[cd->get_name() + " (" + shape + ")"] += cnt;
					recv_shapes[shape] += cnt;
				}
				recv_sites[at] += n;
			}
			auto oi = r.operands.find(static_cast<uint32_t>(ip));
			if (oi != r.operands.end()) {
				uint64_t scalar = 0, str = 0;
				for (int k = 0; k < 8; ++k) opnd[k] += oi->second[k];
				scalar = oi->second[k_cov_opnd_int] + oi->second[k_cov_opnd_float] + oi->second[k_cov_opnd_mixed] + oi->second[k_cov_opnd_bool];
				str = oi->second[k_cov_opnd_string];
				if (scalar) scalar_sites[at] += scalar;
				if (str) string_sites[at] += str;
			}
		}
	}
	std::ostringstream o;
	const auto top_sites = [&](const std::map<std::string, uint64_t>& sites, const char* indent) {
		std::vector<std::pair<uint64_t, std::string>> v;
		for (const auto& [s, n] : sites) v.emplace_back(n, s);
		std::sort(v.rbegin(), v.rend());
		for (size_t i = 0; i < v.size() && i < top; ++i) o << indent << lpad(num(v[i].first), 10) << "  " << pct(v[i].first, total) << "  " << v[i].second << "\n";
	};
	o << "== VM execution coverage (the stack loop's operations; a register body's words are not counted)\n";
	o << "executed operations " << num(total) << " | chunks " << rows.size() << "\n\n";
	o << "-- operations by instruction family, each with its top sites (function file:line, the instruction)\n";
	{
		std::vector<std::pair<uint64_t, size_t>> v;
		for (size_t k = 0; k < static_cast<size_t>(fam::count); ++k) if (families[k]) v.emplace_back(families[k], k);
		std::sort(v.rbegin(), v.rend());
		for (const auto& [n, k] : v) {
			o << "  " << pad(fam_name(static_cast<fam>(k)), 50) << lpad(num(n), 12) << "  " << pct(n, total) << "\n";
			if (n * 1000 >= total) { top_sites(fam_sites[k], "      "); }   // a family under 0.1% of the run lists no sites
		}
	}
	o << "\n-- member and method operations by receiver\n";
	{
		static const char* const kn[] = { "script class instance", "host object", "array", "map", "string", "null", "other", "-" };
		uint64_t all = 0; for (int k = 0; k < 7; ++k) all += recv_kinds[k];
		for (int k = 0; k < 7; ++k) if (recv_kinds[k]) o << "  " << pad(kn[k], 50) << lpad(num(recv_kinds[k]), 12) << "  " << pct(recv_kinds[k], all) << " of member ops\n";
		o << "  instance receivers by class shape:\n";
		std::vector<std::pair<uint64_t, std::string>> v;
		for (const auto& [s, c] : recv_shapes) v.emplace_back(c, s);
		std::sort(v.rbegin(), v.rend());
		for (const auto& [c, s] : v) o << "    " << pad(s, 48) << lpad(num(c), 12) << "  " << pct(c, all) << "\n";
		o << "  top classes:\n";
		v.clear();
		for (const auto& [s, c] : recv_classes) v.emplace_back(c, s);
		std::sort(v.rbegin(), v.rend());
		for (size_t i = 0; i < v.size() && i < top; ++i) o << "    " << pad(v[i].second, 60) << lpad(num(v[i].first), 12) << "  " << pct(v[i].first, total) << "\n";
		o << "  top member sites:\n";
		v.clear();
		for (const auto& [s, c] : recv_sites) v.emplace_back(c, s);
		std::sort(v.rbegin(), v.rend());
		for (size_t i = 0; i < v.size() && i < top; ++i) o << "    " << lpad(num(v[i].first), 10) << "  " << pct(v[i].first, total) << "  " << v[i].second << "\n";
	}
	o << "\n-- arithmetic and comparisons by operand kinds\n";
	{
		static const char* const kn[] = { "int / int", "float / float", "int / float mixed", "bool", "string", "object (operator overload)", "container", "unknown (environment or element operand)" };
		uint64_t all = 0; for (int k = 0; k < 8; ++k) all += opnd[k];
		for (int k = 0; k < 8; ++k) if (opnd[k]) o << "  " << pad(kn[k], 50) << lpad(num(opnd[k]), 12) << "  " << pct(opnd[k], all) << "\n";
		std::vector<std::pair<uint64_t, std::string>> v;
		for (const auto& [s, c] : scalar_sites) v.emplace_back(c, s);
		std::sort(v.rbegin(), v.rend());
		o << "  top scalar sites:\n";
		for (size_t i = 0; i < v.size() && i < top; ++i) o << "    " << lpad(num(v[i].first), 10) << "  " << pct(v[i].first, total) << "  " << v[i].second << "\n";
		v.clear();
		for (const auto& [s, c] : string_sites) v.emplace_back(c, s);
		std::sort(v.rbegin(), v.rend());
		o << "  top string sites:\n";
		for (size_t i = 0; i < v.size() && i < top; ++i) o << "    " << lpad(num(v[i].first), 10) << "  " << pct(v[i].first, total) << "  " << v[i].second << "\n";
	}
	o << "\n-- calls by callee (" << num(general_call_count) << " calls)\n";
	{
		std::vector<std::pair<uint64_t, std::string>> v;
		for (const auto& [s, c] : general_calls) v.emplace_back(c, s);
		std::sort(v.rbegin(), v.rend());
		for (size_t i = 0; i < v.size() && i < top; ++i) o << "    " << lpad(num(v[i].first), 10) << "  " << v[i].second << "\n";
	}
	opcode_tables(o, rows, total, top);
	return o.str();
}

std::vector<coverage_line> coverage_lines(const std::vector<std::shared_ptr<coverage_tables>>& tables) {
	std::map<std::tuple<std::string, std::string, uint32_t>, coverage_line> by_line;
	std::map<std::tuple<std::string, std::string, uint32_t>, std::map<std::string, uint64_t>> instructions;
	for (const coverage_chunk* rp : all_rows(tables)) {
		const coverage_chunk& r = *rp;
		for (size_t ip = 0; ip < r.general.size(); ++ip) {
			const uint64_t n = r.general[ip];
			if (!n) continue;
			const std::string& file = r.file[ip] < r.files.size() ? r.files[r.file[ip]] : r.files.front();
			const auto key = std::make_tuple(r.name, file, r.line[ip]);
			coverage_line& row = by_line[key];
			if (row.function.empty()) { row.function = r.name; row.file = file; row.line = r.line[ip]; }
			row.operations += n;
			instructions[key][instruction_detail_row(r, ip)] += n;
		}
	}
	std::vector<coverage_line> result;
	result.reserve(by_line.size());
	for (auto& [key, row] : by_line) {
		uint64_t best = 0;
		for (const auto& [text, n] : instructions[key]) { if (n > best) { best = n; row.busiest = text; } }
		result.push_back(std::move(row));
	}
	return result;
}

std::string coverage_lines_text(const std::vector<std::shared_ptr<coverage_tables>>& tables) {
	std::ostringstream o;
	auto clean = [](std::string s) { for (char& c : s) { if (c == '\t' || c == '\n' || c == '\r') c = ' '; } return s; };
	for (const coverage_line& row : coverage_lines(tables)) {
		o << "row\t" << clean(row.function) << "\t" << clean(row.file) << ":" << row.line << "\toperations=" << row.operations
		  << "\tbusiest=" << clean(row.busiest) << "\n";
	}
	return o.str();
}

} // namespace jai::vm

// ===== The copy and front-loading census (detail/copy_census.hpp) =====
// Per-thread tables (registered once, never freed), merged and written at exit to JAI_COPY_CENSUS=<file> (a report) and
// <file>.tsv (one row per site, flags, opcode and caller address). Caller addresses are symbolized with their inline chains.

#include <jaiscript/detail/copy_census.hpp>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <tuple>
#include <unordered_map>
#include <vector>
#if defined(_MSC_VER)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>
#include <intrin.h>
#pragma comment(lib, "dbghelp.lib")
#define JAI_CENSUS_NOINLINE __declspec(noinline)
#else
#define JAI_CENSUS_NOINLINE __attribute__((noinline))
#endif

namespace jai::census {

namespace {
	constexpr size_t k_sites = static_cast<size_t>(site::count);
	const char* const k_site_ids[] = {
#define JAI_CENSUS_ID(id, group, text) #id,
		JAI_CENSUS_SITES(JAI_CENSUS_ID)
#undef JAI_CENSUS_ID
	};
	const char* const k_site_groups[] = {
#define JAI_CENSUS_GROUP(id, group, text) group,
		JAI_CENSUS_SITES(JAI_CENSUS_GROUP)
#undef JAI_CENSUS_GROUP
	};
	const char* const k_site_texts[] = {
#define JAI_CENSUS_TEXT(id, group, text) text,
		JAI_CENSUS_SITES(JAI_CENSUS_TEXT)
#undef JAI_CENSUS_TEXT
	};
	constexpr uint16_t k_no_op = 0xFFFF;

	inline uint64_t mix64(uint64_t x) noexcept { x ^= x >> 33; x *= 0xff51afd7ed558ccdull; x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ull; x ^= x >> 33; return x; }

	struct ra_key {
		const void* ra; uint32_t flags; uint16_t s; uint16_t op;
		bool operator==(const ra_key&) const = default;
	};
	struct ra_hash { size_t operator()(const ra_key& k) const noexcept { return static_cast<size_t>(mix64(reinterpret_cast<uintptr_t>(k.ra) ^ (uint64_t(k.flags) << 24) ^ (uint64_t(k.s) << 56) ^ (uint64_t(k.op) << 40))); } };
	struct stats { uint64_t n = 0, weight = 0, unique = 0, src_watched = 0, src_same = 0, src_soon = 0, dst_watched = 0, dst_same = 0, dst_soon = 0; };

	struct line_key {
		const void* row; uint32_t ip; uint32_t flags; uint16_t s;
		bool operator==(const line_key&) const = default;
	};
	struct line_hash { size_t operator()(const line_key& k) const noexcept { return static_cast<size_t>(mix64(reinterpret_cast<uintptr_t>(k.row) ^ (uint64_t(k.ip) << 20) ^ (uint64_t(k.flags) << 40) ^ (uint64_t(k.s) << 58))); } };
	struct line_stats { uint64_t n = 0, weight = 0; std::string where; };

	struct watch { stats* st; uint64_t instr; bool dst; };

	struct thread_tables {
		std::unordered_map<ra_key, stats, ra_hash> by_ra;
		std::unordered_map<line_key, line_stats, line_hash> by_line;
		std::unordered_map<std::string, uint64_t> by_name;
		std::unordered_map<const void*, watch> watched;
		uint64_t instr = 0;
		uint16_t op = k_no_op;
		const void* row = nullptr;
		uint32_t ip = 0;
		const char* name = "";
		const char* file = "";
		uint32_t line = 0;
		int depth = 0;
		uint64_t weight = 0;
	};

	// a deep copy's caller stack: the event's address is a token naming the interned stack (the symbolizer prints its frames)
	constexpr size_t k_stack_frames = 6;
	struct stack_rec { const void* f[k_stack_frames] = {}; };
	struct stack_hash { size_t operator()(const stack_rec& s) const noexcept { uint64_t x = 0; for (const void* p : s.f) x = mix64(x ^ reinterpret_cast<uintptr_t>(p)); return static_cast<size_t>(x); } };
	struct stack_eq { bool operator()(const stack_rec& a, const stack_rec& b) const noexcept { return std::memcmp(a.f, b.f, sizeof a.f) == 0; } };

	struct registry { std::mutex m; std::vector<thread_tables*> all; std::unordered_map<const void*, const stack_rec*> stacks; };
	registry& reg() { static registry* r = new registry; return *r; }   // never destroyed: hooks run during teardown

	const void* stack_token(unsigned skip) {
		stack_rec s;
#if defined(_MSC_VER)
		RtlCaptureStackBackTrace(skip + 1, static_cast<DWORD>(k_stack_frames), const_cast<void**>(s.f), nullptr);
#endif
		thread_local std::unordered_map<stack_rec, const stack_rec*, stack_hash, stack_eq>* tokens = nullptr;
		if (!tokens) tokens = new std::unordered_map<stack_rec, const stack_rec*, stack_hash, stack_eq>;
		auto it = tokens->find(s);
		if (it != tokens->end()) return it->second;
		const stack_rec* kept = new stack_rec(s);
		tokens->emplace(s, kept);
		std::lock_guard<std::mutex> lock(reg().m);
		reg().stacks.emplace(kept, kept);
		return kept;
	}

	thread_tables& tt() {
		thread_local thread_tables* t = nullptr;
		if (!t) [[unlikely]] {
			t = new thread_tables;
			std::lock_guard<std::mutex> lock(reg().m);
			reg().all.push_back(t);
		}
		return *t;
	}

	stats& record(thread_tables& t, site s, const void* where, uint32_t flags, uint64_t weight) {
		stats& st = t.by_ra[ra_key{where, flags, static_cast<uint16_t>(s), t.op}];
		++st.n;
		st.weight += weight;
		line_stats& ls = t.by_line[line_key{t.row, t.ip, flags, static_cast<uint16_t>(s)}];
		if (ls.n == 0) {
			if (!t.row) { ls.where = "(no vm position)"; }
			else {
				std::string file = t.file ? t.file : "";
				const size_t slash = file.find_last_of("/\\");
				if (slash != std::string::npos) file = file.substr(slash + 1);
				ls.where = std::string(t.name && *t.name ? t.name : "<top>") + " @ " + file + ":" + std::to_string(t.line);
			}
		}
		++ls.n;
		ls.weight += weight;
		return st;
	}
}

// a lookup or an elision records its caller stack (its hooks sit in small functions the vm calls from many places); the
// refcount hooks keep the one address
JAI_CENSUS_NOINLINE void hit(site s, uint32_t flags) noexcept {
	const bool stack = s != site::rc_add && s != site::value_copy_ctor && s != site::value_copy_assign;
	record(tt(), s, stack ? stack_token(1) : JAI_CENSUS_RA(), flags, 1);
}
JAI_CENSUS_NOINLINE void hit_at(site s, const void* where, uint32_t flags) noexcept { record(tt(), s, where, flags, 1); }
JAI_CENSUS_NOINLINE void hit_named(site s, const char* name, size_t name_size, uint32_t flags) noexcept {
	thread_tables& t = tt();
	record(t, s, stack_token(1), flags, 1);
	std::string key = std::to_string(static_cast<unsigned>(s)) + "\t" + std::to_string(flags) + "\t" + std::string(name ? name : "", name ? name_size : 0);
	++t.by_name[key];
}
JAI_CENSUS_NOINLINE void rc_add() noexcept { record(tt(), site::rc_add, JAI_CENSUS_RA(), 0, 1); }

void set_position(uint16_t op, const void* row, uint32_t ip, const char* name, const char* file, uint32_t line) noexcept {
	thread_tables& t = tt();
	++t.instr;
	t.op = op; t.row = row; t.ip = ip; t.name = name; t.file = file; t.line = line;
}

void clear_position() noexcept {
	thread_tables& t = tt();
	t.op = k_no_op; t.row = nullptr; t.ip = 0; t.name = ""; t.file = ""; t.line = 0;
}

void add_weight(uint64_t n) noexcept { tt().weight += n; }

JAI_CENSUS_NOINLINE copy_scope::copy_scope(site s_, const void* where_, const void* src_, uint32_t flags_) noexcept
	: s(s_), where(where_ ? where_ : JAI_CENSUS_RA()), src(src_), flags(flags_), outer(false) {
	thread_tables& t = tt();
	outer = t.depth == 0;
	++t.depth;
	if (outer) { t.weight = 0; where = stack_token(1); } else { ++t.weight; }
}

void copy_scope::finish(const void* dst) noexcept { dst_ = dst; }

copy_scope::~copy_scope() {
	thread_tables& t = tt();
	--t.depth;
	if (!outer) return;
	stats& st = record(t, s, where, flags, t.weight + 1);
	if (flags & k_src_unique) ++st.unique;
	if (src) { ++st.src_watched; t.watched[src] = watch{&st, t.instr, false}; }
	if (dst_ && dst_ != src) { ++st.dst_watched; t.watched[dst_] = watch{&st, t.instr, true}; }
}

void node_freed(const void* node) noexcept {
	thread_tables& t = tt();
	if (t.watched.empty()) return;
	auto it = t.watched.find(node);
	if (it == t.watched.end()) return;
	const uint64_t d = t.instr - it->second.instr;
	stats& st = *it->second.st;
	if (it->second.dst) { if (d == 0) ++st.dst_same; else if (d <= 8) ++st.dst_soon; }
	else { if (d == 0) ++st.src_same; else if (d <= 8) ++st.src_soon; }
	t.watched.erase(it);
}

namespace {
	const char* raw_index_name(uint32_t i) {
		static const char* const names[] = { "null", "int", "float", "string", "char", "bool", "array", "map", "object", "function", "reference",
			"shared_ptr", "weak_ptr", "invalid", "cpp_bound", "parallel_borrow", "utf8_string", "vec2", "ivec2", "vec3", "ivec3", "vec4", "color" };
		return i < sizeof(names) / sizeof(names[0]) ? names[i] : "?";
	}
	std::string flags_text(site s, uint32_t f) {
		switch (s) {
		case site::deep_clone: case site::copy_assign: case site::string_detach: {
			static const char* const kinds[] = { "other", "array<Class>", "typed array", "array<var>", "map", "instance", "cpp object", "shared_ptr deep", "reference", "string" };
			const uint32_t k = (f >> 4) & 0xF;
			std::string out = s == site::deep_clone ? (k < 10 ? kinds[k] : "?") : "";
			if (f & k_src_unique) out += out.empty() ? "src unique" : ", src unique";
			return out.empty() ? "-" : out;
		}
		case site::param_clone: case site::decl_clone: {
			static const char* const why[] = { "?", "no alias fn (lambda/method/unproven callee)", "ref escaping", "alias disallowed (kind)", "read-only proof refused",
				"no alias home (not a candidate)", "local alias refused" };
			static const char* const elide[] = { "", "args not on stack", "argument is a reference", "argument shared (not unique)", "converted (other node)" };
			const uint32_t w = f & 0xFF, e = (f >> 8) & 0xF;
			std::string out = w < 7 ? why[w] : "?";
			if (e && e < 5) out += std::string("; elide: ") + elide[e];
			return out;
		}
		case site::value_copy_ctor: case site::value_copy_assign: case site::map_key_hash:
			return f == 0x80 ? "string probe" : raw_index_name(f);
		case site::typed_slot_convert: {
			static const char* const verdicts[] = { "identity", "identity_exact", "converted", "reject", "reject_class", "container_mismatch", "handle_target", "needs_ctor", "needs_to_x", "needs_to_bool" };
			std::string out = (f & 0x80) ? "failed" : ((f & 0x3F) >= 1 && (f & 0x3F) <= 10 ? verdicts[(f & 0x3F) - 1] : "?");
			if (f & 0x40) out += " (untyped target)";
			return out;
		}
		case site::compile_chunk: {
			static const char* const forms[] = { "?", "program", "callable", "standalone expression", "standalone declaration" };
			return f < 5 ? forms[f] : "?";
		}
		case site::field_slot_scan: case site::field_slot_hash: return std::to_string(f) + " slots";
		case site::move_hit: {
			static const char* const hits[] = { "?", "return: own slot moves (NRVO)", "return: temporary handed out", "parameter: read-only alias", "parameter: prvalue elided",
				"local: read-only alias", "take_for_assignment: moved", "element store: instance moved", "store: prvalue moved",
				"default argument: prvalue elided" };
			return f < 10 ? hits[f] : "?";
		}
		default: return f ? std::to_string(f) : "-";
		}
	}
	std::string op_text(uint16_t op) {
		if (op == k_no_op) return "(host)";
		return std::string(vm::opcode_name(static_cast<vm::opcode>(op)));
	}
	std::string tidy(std::string n) {
		for (const char* strip : { "`anonymous namespace'::", "jai::vm::", "jai::detail::", "jai::census::", "jai::", "class ", "struct " }) {
			for (size_t p; (p = n.find(strip)) != std::string::npos;) n.erase(p, std::strlen(strip));
		}
		if (n.size() > 110) n = n.substr(0, 107) + "...";
		return n;
	}

#if defined(_MSC_VER)
	struct symbolizer {
		HANDLE proc = GetCurrentProcess();
		bool ok = false;
		std::unordered_map<const void*, std::string> cache;
		symbolizer() {
			SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
			ok = SymInitialize(proc, nullptr, TRUE) != FALSE;
		}
		~symbolizer() { if (ok) SymCleanup(proc); }
		static std::string base(const char* path) {
			std::string f = path ? path : "";
			const size_t slash = f.find_last_of("/\\");
			return slash == std::string::npos ? f : f.substr(slash + 1);
		}
		// a stack token: its frames, innermost first, joined by " < " (the counting wrapper's own frame left out)
		const std::string& operator()(const void* ra) {
			auto it = cache.find(ra);
			if (it != cache.end()) return it->second;
			std::string out;
			auto st = reg().stacks.find(ra);
			if (st != reg().stacks.end()) {
				for (const void* f : st->second->f) {
					if (!f) break;
					const std::string& text = frame(f);
					if (text.rfind("script_value::clone ", 0) == 0 || text.rfind("script_value::clone(", 0) == 0 || text == "script_value::clone") continue;
					out += out.empty() ? text : " < " + text;
				}
				return cache.emplace(ra, std::move(out)).first->second;
			}
			out = frame(ra);
			return cache.emplace(ra, std::move(out)).first->second;
		}
		std::unordered_map<const void*, std::string> frames_cache;
		// the call's chain, outermost function first: "fn [file:line] > inlined [file:line] > ..."
		const std::string& frame(const void* ra) {
			auto it = frames_cache.find(ra);
			if (it != frames_cache.end()) return it->second;
			std::string out;
			if (!ok || !ra) { out = "?"; }
			else {
				const DWORD64 a = reinterpret_cast<DWORD64>(ra) - 1;   // a return address: step back into the call
				alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 1024];
				SYMBOL_INFO* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
				std::vector<std::string> frames;   // innermost first
				{
					sym->SizeOfStruct = sizeof(SYMBOL_INFO); sym->MaxNameLen = 1000;
					DWORD64 first = 0;
					SymFromAddr(proc, a, &first, sym);   // loads the module's symbols (deferred loads) before the inline queries
				}
				const DWORD inlines = SymAddrIncludeInlineTrace(proc, a);
				DWORD ctx = 0, idx = 0;
				if (inlines && SymQueryInlineTrace(proc, a, 0, a, a, &ctx, &idx)) {
					for (DWORD i = 0; i < inlines; ++i) {
						std::memset(buf, 0, sizeof buf);
						sym->SizeOfStruct = sizeof(SYMBOL_INFO); sym->MaxNameLen = 1000;
						DWORD64 disp = 0;
						std::string fr = SymFromInlineContext(proc, a, ctx + i, &disp, sym) ? tidy(sym->Name) : "?";
						IMAGEHLP_LINE64 line{}; line.SizeOfStruct = sizeof(line); DWORD ld = 0;
						if (SymGetLineFromInlineContext(proc, a, ctx + i, 0, &ld, &line)) fr += " [" + base(line.FileName) + ":" + std::to_string(line.LineNumber) + "]";
						frames.push_back(fr);
					}
				}
				std::memset(buf, 0, sizeof buf);
				sym->SizeOfStruct = sizeof(SYMBOL_INFO); sym->MaxNameLen = 1000;
				DWORD64 disp = 0;
				std::string outer = SymFromAddr(proc, a, &disp, sym) ? tidy(sym->Name) : "?";
				if (inlines == 0) {
					IMAGEHLP_LINE64 line{}; line.SizeOfStruct = sizeof(line); DWORD ld = 0;
					if (SymGetLineFromAddr64(proc, a, &ld, &line)) outer += " [" + base(line.FileName) + ":" + std::to_string(line.LineNumber) + "]";
				}
				out = outer;
				for (auto f = frames.rbegin(); f != frames.rend(); ++f) out += " > " + *f;
			}
			return frames_cache.emplace(ra, std::move(out)).first->second;
		}
	};
#else
	struct symbolizer {
		std::unordered_map<const void*, std::string> cache;
		const std::string& operator()(const void* ra) {
			auto it = cache.find(ra);
			if (it != cache.end()) return it->second;
			char b[32]; std::snprintf(b, sizeof b, "%p", ra);
			return cache.emplace(ra, b).first->second;
		}
	};
#endif

	std::string pct(uint64_t a, uint64_t b) {
		char buf[32];
		std::snprintf(buf, sizeof buf, "%5.1f%%", b ? 100.0 * static_cast<double>(a) / static_cast<double>(b) : 0.0);
		return buf;
	}

	void write_census(const char* path) {
		std::vector<thread_tables*> all;
		{ std::lock_guard<std::mutex> lock(reg().m); all = reg().all; }
		std::unordered_map<ra_key, stats, ra_hash> by_ra;
		std::map<std::tuple<uint16_t, uint32_t, std::string>, line_stats> by_line;
		std::map<std::string, uint64_t> by_name;
		uint64_t instr = 0;
		for (thread_tables* t : all) {
			instr += t->instr;
			for (const auto& [k, v] : t->by_ra) {
				stats& d = by_ra[k];
				d.n += v.n; d.weight += v.weight; d.unique += v.unique; d.src_watched += v.src_watched; d.src_same += v.src_same; d.src_soon += v.src_soon;
				d.dst_watched += v.dst_watched; d.dst_same += v.dst_same; d.dst_soon += v.dst_soon;
			}
			for (const auto& [k, v] : t->by_line) {
				line_stats& d = by_line[{k.s, k.flags, v.where}];
				d.n += v.n; d.weight += v.weight;
			}
			for (const auto& [k, v] : t->by_name) by_name[k] += v;
		}
		symbolizer sym;
		std::ofstream tsv(std::string(path) + ".tsv", std::ios::binary | std::ios::trunc);
		tsv << "site\tgroup\tflags\top\tcaller\tn\tweight\tunique\tsrc_watched\tsrc_same\tsrc_soon\tdst_watched\tdst_same\tdst_soon\n";
		for (const auto& [k, v] : by_ra) {
			tsv << k_site_ids[k.s] << "\t" << k_site_groups[k.s] << "\t" << flags_text(static_cast<site>(k.s), k.flags) << "\t" << op_text(k.op) << "\t" << sym(k.ra) << "\t"
			    << v.n << "\t" << v.weight << "\t" << v.unique << "\t" << v.src_watched << "\t" << v.src_same << "\t" << v.src_soon << "\t"
			    << v.dst_watched << "\t" << v.dst_same << "\t" << v.dst_soon << "\n";
		}
		std::ofstream lines(std::string(path) + ".lines.tsv", std::ios::binary | std::ios::trunc);
		lines << "site\tflags\twhere\tn\tweight\n";
		for (const auto& [k, v] : by_line) {
			lines << k_site_ids[std::get<0>(k)] << "\t" << flags_text(static_cast<site>(std::get<0>(k)), std::get<1>(k)) << "\t" << std::get<2>(k) << "\t" << v.n << "\t" << v.weight << "\n";
		}
		std::ofstream names(std::string(path) + ".names.tsv", std::ios::binary | std::ios::trunc);
		names << "site\tflags\tname\tn\n";
		for (const auto& [k, v] : by_name) {
			const size_t a = k.find('\t'), b = k.find('\t', a + 1);
			const unsigned s = static_cast<unsigned>(std::stoul(k.substr(0, a)));
			const uint32_t f = static_cast<uint32_t>(std::stoul(k.substr(a + 1, b - a - 1)));
			names << k_site_ids[s] << "\t" << flags_text(static_cast<site>(s), f) << "\t" << k.substr(b + 1) << "\t" << v << "\n";
		}

		std::ofstream o(path, std::ios::binary | std::ios::trunc);
		o << "copy and front-loading census: " << all.size() << " threads, " << instr << " vm instructions counted\n";
		uint64_t site_n[k_sites] = {}, site_w[k_sites] = {};
		for (const auto& [k, v] : by_ra) { site_n[k.s] += v.n; site_w[k.s] += v.weight; }
		o << "\n== sites (events | weight | per 1k instructions)\n";
		for (size_t s = 0; s < k_sites; ++s) {
			if (!site_n[s]) continue;
			char b[64]; std::snprintf(b, sizeof b, "%.3f", instr ? 1000.0 * static_cast<double>(site_n[s]) / static_cast<double>(instr) : 0.0);
			o << k_site_ids[s] << " | " << k_site_groups[s] << " | " << site_n[s] << " | " << site_w[s] << " | " << b << " | " << k_site_texts[s] << "\n";
		}
		for (size_t s = 0; s < k_sites; ++s) {
			if (!site_n[s]) continue;
			o << "\n== " << k_site_ids[s] << " (" << k_site_texts[s] << "): " << site_n[s] << " events, weight " << site_w[s] << "\n";
			std::map<uint32_t, std::pair<uint64_t, uint64_t>> per_flags;
			std::map<uint16_t, uint64_t> per_op;
			std::unordered_map<const void*, stats> per_ra;
			std::unordered_map<const void*, std::map<uint16_t, uint64_t>> ra_ops;
			for (const auto& [k, v] : by_ra) {
				if (k.s != s) continue;
				per_flags[k.flags].first += v.n; per_flags[k.flags].second += v.weight;
				per_op[k.op] += v.n;
				stats& d = per_ra[k.ra];
				d.n += v.n; d.weight += v.weight; d.unique += v.unique; d.src_watched += v.src_watched; d.src_same += v.src_same; d.src_soon += v.src_soon;
				d.dst_watched += v.dst_watched; d.dst_same += v.dst_same; d.dst_soon += v.dst_soon;
				ra_ops[k.ra][k.op] += v.n;
			}
			o << "-- by flags (events | weight | flags)\n";
			for (const auto& [f, nw] : per_flags) o << "  " << nw.first << " | " << nw.second << " | " << flags_text(static_cast<site>(s), f) << "\n";
			o << "-- by opcode (events | share | op)\n";
			{
				std::vector<std::pair<uint64_t, uint16_t>> v;
				for (const auto& [op, n] : per_op) v.emplace_back(n, op);
				std::sort(v.rbegin(), v.rend());
				for (size_t i = 0; i < v.size() && i < 15; ++i) o << "  " << v[i].first << " | " << pct(v[i].first, site_n[s]) << " | " << op_text(v[i].second) << "\n";
			}
			o << "-- by caller (events | share | weight | src unique | src dies same instr | src dies <=8 | copy dies same instr | copy dies <=8 | top ops | chain)\n";
			{
				std::vector<std::pair<uint64_t, const void*>> v;
				for (const auto& [ra, d] : per_ra) v.emplace_back(d.n, ra);
				std::sort(v.rbegin(), v.rend());
				for (size_t i = 0; i < v.size() && i < 40; ++i) {
					const stats& d = per_ra[v[i].second];
					std::vector<std::pair<uint64_t, uint16_t>> ops;
					for (const auto& [op, n] : ra_ops[v[i].second]) ops.emplace_back(n, op);
					std::sort(ops.rbegin(), ops.rend());
					std::string top;
					for (size_t j = 0; j < ops.size() && j < 3; ++j) top += (j ? ", " : "") + op_text(ops[j].second) + " " + pct(ops[j].first, d.n);
					o << "  " << d.n << " | " << pct(d.n, site_n[s]) << " | " << d.weight << " | " << pct(d.unique, d.n) << " | " << pct(d.src_same, d.src_watched) << " | "
					  << pct(d.src_soon, d.src_watched) << " | " << pct(d.dst_same, d.dst_watched) << " | " << pct(d.dst_soon, d.dst_watched) << " | " << top << " | " << sym(v[i].second) << "\n";
				}
			}
			o << "-- by script line (events | weight | flags | where)\n";
			{
				std::vector<std::tuple<uint64_t, uint64_t, uint32_t, std::string>> v;
				for (const auto& [k, d] : by_line) { if (std::get<0>(k) == s) v.emplace_back(d.n, d.weight, std::get<1>(k), std::get<2>(k)); }
				std::sort(v.rbegin(), v.rend());
				for (size_t i = 0; i < v.size() && i < 25; ++i) o << "  " << std::get<0>(v[i]) << " | " << std::get<1>(v[i]) << " | " << flags_text(static_cast<site>(s), std::get<2>(v[i])) << " | " << std::get<3>(v[i]) << "\n";
			}
			std::vector<std::pair<uint64_t, std::string>> named;
			const std::string prefix = std::to_string(s) + "\t";
			for (const auto& [k, n] : by_name) {
				if (k.compare(0, prefix.size(), prefix) != 0) continue;
				const size_t a = k.find('\t'), b = k.find('\t', a + 1);
				named.emplace_back(n, k.substr(b + 1) + "  (" + flags_text(static_cast<site>(s), static_cast<uint32_t>(std::stoul(k.substr(a + 1, b - a - 1)))) + ")");
			}
			if (!named.empty()) {
				std::sort(named.rbegin(), named.rend());
				o << "-- by name (events | name (reason))\n";
				for (size_t i = 0; i < named.size() && i < 25; ++i) o << "  " << named[i].first << " | " << named[i].second << "\n";
			}
		}
	}

	struct census_writer {
		~census_writer() {
			const char* path = std::getenv("JAI_COPY_CENSUS");
			if (path && *path) write_census(path);
		}
	};
	census_writer the_census_writer;
}

} // namespace jai::census

#endif // JAISCRIPT_VM_COVERAGE
