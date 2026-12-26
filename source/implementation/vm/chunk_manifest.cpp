#include <jaiscript/vm/chunk_manifest.hpp>
#include <jaiscript/detail/regex.hpp>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace jai::vm {

namespace {

	struct manifest_writer {
		std::ostringstream out;
		const string_symbolizer* sym = nullptr;

		std::string id(uint64_t symbol_id) const {
			if (symbol_id == UINT64_MAX) return "-";
			if (!sym) return "#" + std::to_string(symbol_id);
			return esc(std::string(sym->get_string(symbol_id)));
		}
		std::string symidx(const chunk& ch, uint32_t index) const {
			if (index == k_invalid_u32) return "-";
			if (index >= ch.symbols.size()) return "?" + std::to_string(index);
			return id(ch.symbols[index]);
		}
		static std::string u(uint32_t v) { return v == k_invalid_u32 ? std::string("-") : std::to_string(v); }
		static std::string z(size_t v) { return v == SIZE_MAX ? std::string("-") : std::to_string(v); }
		static const char* b(bool v) { return v ? "1" : "0"; }
		static std::string tn(const type_info* t) { return t ? esc(t->type_name) : std::string("-"); }
		static std::string esc(const std::string& s) {
			std::string r;
			for (unsigned char c : s) {
				if (c >= 0x20 && c < 0x7F && c != '\\' && c != '|' && c != ' ') { r += static_cast<char>(c); }
				else { char h[8]; std::snprintf(h, sizeof h, "\\x%02X", c); r += h; }
			}
			return r;
		}
		static std::string hex64(uint64_t v) { char h[24]; std::snprintf(h, sizeof h, "%016llx", static_cast<unsigned long long>(v)); return h; }
		static std::string node(const ast_node* n) {
			if (!n) return "-";
			return std::to_string(static_cast<int>(n->get_type())) + "@" + std::to_string(n->location.line) + ":" + std::to_string(n->location.column);
		}
		std::string ins(const vm_instruction& i) const {
			return std::string(opcode_name(i.op)) + " " + std::to_string(i.a) + " " + std::to_string(i.b) + " " + std::to_string(i.c);
		}
		std::string constant(const script_value& v) const {
			std::string r;
			switch (v.raw_storage_index()) {
			case script_value::TYPEID_NULL: r = "null"; break;
			case script_value::TYPEID_INT: r = "i:" + std::to_string(v.unchecked_as_int()); break;
			case script_value::TYPEID_FLOAT: { const double d = v.unchecked_as_float(); uint64_t bits = 0; std::memcpy(&bits, &d, sizeof bits); r = "f:" + hex64(bits); break; }
			case script_value::TYPEID_STRING: r = "s:" + esc(std::string(v.unchecked_as_string())); break;
			case script_value::TYPEID_BOOL: r = std::string("b:") + (v.unchecked_as_bool() ? "1" : "0"); break;
			default: r = "k" + std::to_string(v.raw_storage_index()) + ":" + esc(v.to_string()); break;
			}
			return r + " tag=" + tn(v.get_type_info().get());
		}
		std::string operand(const chunk& ch, const fused_operand& o) const {
			std::string r = "{slot=" + u(o.slot) + " sym=" + symidx(ch, o.symbol) + " const=" + u(o.const_index) + " flags=" + std::to_string(o.load_flags) +
			                " ident=" + u(o.ident_node) + (o.member_node != k_invalid_u32 ? " member=" + u(o.member_node) : std::string()) + " direct=" + b(o.direct) +
			                (o.this_slot ? " this_slot=" + std::to_string(o.this_slot - 1) : std::string());
			return r + "}";
		}

		void write(const chunk& ch, const std::string& label, int depth) {
			const std::string pre(static_cast<size_t>(depth) * 2, ' ');
			out << pre << "chunk " << label << " name=" << esc(ch.function_name) << " locals=" << ch.local_count << " body=" << b(ch.is_function_body)
			    << " frame_env=" << b(ch.needs_frame_env) << " builtin_indexed=" << b(ch.builtin_indexed) << " method_env_reusable=" << b(ch.method_env_reusable)
			    << " pinned_decls=" << ch.pinned_decls.size() << "\n";
			out << pre << "code " << ch.code.size() << "\n";
			for (size_t i = 0; i < ch.code.size(); ++i) {
				out << pre << " " << i << " " << ins(ch.code[i]);
				if (i < ch.stmt_nodes.size()) { out << " stmt=" << node(ch.stmt_nodes[i]); }
				if (i < ch.ident_nodes.size()) { out << " ident=" << u(ch.ident_nodes[i]); }
				if (i < ch.this_field_slots.size() && ch.this_field_slots[i]) { out << " this_slot=" << (ch.this_field_slots[i] - 1); }
				out << "\n";
			}
			std::string lean;
			for (size_t i = 0; i < ch.code.size(); ++i) { if (ch.code[i].lean) { lean += " " + std::to_string(i) + ":" + std::to_string(ch.code[i].lean); } }
			if (!lean.empty()) { out << pre << "lean" << lean << "\n"; }
			out << pre << "constants " << ch.constants.size() << "\n";
			for (size_t i = 0; i < ch.constants.size(); ++i) { out << pre << " " << i << " " << constant(ch.constants[i]) << "\n"; }
			for (const chunk::held_read& read : ch.held_reads) { out << pre << "held " << read.ip << (read.wide ? " wide " : " ") << read.constant << "\n"; }
			if (!ch.regex_constants.empty()) {
				out << pre << "regex_constants " << ch.regex_constants.size() << "\n";
				for (size_t i = 0; i < ch.regex_constants.size(); ++i) {
					const auto& rc = ch.regex_constants[i];
					out << pre << " " << i << " pattern=" << esc(rc.re ? detail::regex::pattern_of(*rc.re) : std::string()) << " flags="
					    << esc(rc.re ? detail::regex::flags_of(*rc.re) : std::string()) << " argc=" << rc.argc << "\n";
				}
			}
			if (!ch.namespace_cells.empty()) { out << pre << "namespace_cells " << ch.namespace_cells.size() << "\n"; }
			out << pre << "symbols " << ch.symbols.size() << "\n";
			for (size_t i = 0; i < ch.symbols.size(); ++i) { out << pre << " " << i << " " << id(ch.symbols[i]) << "\n"; }
			out << pre << "messages " << ch.messages.size() << "\n";
			for (size_t i = 0; i < ch.messages.size(); ++i) { out << pre << " " << i << " " << esc(std::string(ch.messages[i])) << "\n"; }
			out << pre << "nodes " << ch.nodes.size() << "\n";
			for (size_t i = 0; i < ch.nodes.size(); ++i) { out << pre << " " << i << " " << node(ch.nodes[i].get()) << "\n"; }
			out << pre << "call_arg_zones";
			for (const auto& z : ch.call_arg_zones) { out << " " << z.first << "-" << z.second; }
			out << "\n" << pre << "reference_slots";
			for (uint32_t s : ch.reference_slots) { out << " " << s; }
			if (!ch.alias_slots.empty()) {
				out << "\n" << pre << "alias_slots";
				for (uint32_t s : ch.alias_slots) { out << " " << s; }
			}
			if (!ch.operand_slots.empty()) {
				out << "\n" << pre << "operand_slots";
				for (uint32_t s : ch.operand_slots) { out << " " << s; }
			}
			if (!ch.debug_locals.empty()) {
				out << "\n" << pre << "debug_locals";
				for (const auto& l : ch.debug_locals) {
					out << " " << id(l.symbol) << "/" << l.slot << "/" << l.first_ip << "-" << u(l.end_ip);
				}
			}
			out << "\n" << pre << "call_sites " << ch.call_sites.size() << "\n";
			for (size_t i = 0; i < ch.call_sites.size(); ++i) {
				const call_site& s = ch.call_sites[i];
				out << pre << " " << i << " args=[";
				for (size_t k = 0; k < s.arg_symbols.size(); ++k) {
					out << (k ? " " : "") << id(s.arg_symbols[k]) << "/" << (k < s.arg_slots.size() ? u(s.arg_slots[k]) : std::string("?"))
					    << "/" << (k < s.arg_global.size() ? std::to_string(s.arg_global[k]) : std::string("?"))
					    << "/" << (k < s.arg_lvalue_nodes.size() ? u(s.arg_lvalue_nodes[k]) : std::string("-"));
				}
				out << "] staged=[";
				for (uint32_t slot : s.staged_argument_slots) { out << slot << " "; }
				out << "] member=" << u(s.member_node) << " call=" << u(s.call_node) << " recv=" << id(s.receiver_symbol) << "/" << u(s.receiver_slot)
				    << " bi=" << s.bi_array << "," << s.bi_map << "," << s.bi_string
				    << (s.in_place_check ? " in_place" : "") << (s.operand_asked ? " asked" : "") << (s.operand_placed ? " placed" : "") << (s.answers_for != UINT64_MAX ? " for=" + id(s.answers_for) : std::string()) << (s.property_node != k_invalid_u32 ? " property=" + u(s.property_node) : std::string())
				    << (s.compound ? " compound=" + std::to_string(static_cast<int>(s.compound->general.op)) + "/" + u(s.compound->general.a) + "/" + u(s.compound->general.b) + "/" + u(s.compound->general.c) +
				                         " object=" + u(s.compound->object.a) + " skip=" + u(s.compound->skip) + " gives=" + s.compound->result : std::string())
				    << " callee=" << operand(ch, s.callee);
				if (i < ch.call_site_this_fields.size()) {
					for (size_t k = 0; k < ch.call_site_this_fields[i].size(); ++k) {
						if (ch.call_site_this_fields[i][k].slot) { out << " this_arg=" << k << ":" << (ch.call_site_this_fields[i][k].slot - 1); }
					}
				}
				out << "\n";
			}
			if (!ch.switch_tables.empty()) {
				out << pre << "switch_tables " << ch.switch_tables.size() << "\n";
				for (size_t i = 0; i < ch.switch_tables.size(); ++i) {
					const chunk::switch_table& t = ch.switch_tables[i];
					out << pre << " " << i << " subject=" << operand(ch, t.subject) << " no_match=" << t.no_match << " constant=" << b(t.constant_keys) << " cases=[";
					for (size_t k = 0; k < t.keys.size(); ++k) { out << (k ? " " : "") << operand(ch, t.keys[k]) << "->" << t.targets[k]; }
					out << "]\n";
				}
			}
			out << pre << "function_protos " << ch.function_protos.size() << "\n";
			for (size_t i = 0; i < ch.function_protos.size(); ++i) {
				const function_proto& p = ch.function_protos[i];
				out << pre << " " << i << " decl=" << (p.decl ? esc(std::string(p.decl->name)) : std::string("-")) << " coroutine=" << b(p.is_coroutine) << "\n";
			}
			out << pre << "closure_protos " << ch.closure_protos.size() << "\n";
			for (size_t i = 0; i < ch.closure_protos.size(); ++i) {
				const closure_proto& p = ch.closure_protos[i];
				out << pre << " " << i << " lambda=" << node(p.lambda.get()) << " default_capture=" << static_cast<int>(p.default_capture) << " this=" << b(p.captures_this) << " instance=" << b(p.uses_instance) << " outer=[";
				for (const auto& o : p.outer_slot_plan) { out << "(" << id(o.first) << " " << o.second << ")"; }
				out << "] used=[";
				for (uint64_t v : p.used_variables) { out << id(v) << " "; }
				out << "] captures=[";
				for (const auto& c : p.captures) { out << "(" << id(c.symbol_id) << " " << b(c.by_reference) << " " << z(c.outer_slot) << ")"; }
				out << "]\n";
			}
			out << pre << "destructure_protos " << ch.destructure_protos.size() << "\n";
			for (size_t i = 0; i < ch.destructure_protos.size(); ++i) {
				out << pre << " " << i;
				for (const auto& n : ch.destructure_protos[i].names) { out << " (" << id(n.first) << " " << n.second << ")"; }
				out << (ch.destructure_protos[i].declares_vars ? " var\n" : "\n");
			}
			out << pre << "iter_protos " << ch.iter_protos.size() << "\n";
			for (size_t i = 0; i < ch.iter_protos.size(); ++i) {
				const iter_proto& p = ch.iter_protos[i];
				out << pre << " " << i << " var=" << id(p.var_symbol) << " slot=" << z(p.slot) << " ref=" << b(p.is_reference) << " const=" << b(p.is_const);
				if (p.element_proof) { out << " proof=" << tn(p.element_proof); }
				out << "\n";
			}
			out << pre << "text_append_protos " << ch.text_append_protos.size() << "\n";
			for (size_t i = 0; i < ch.text_append_protos.size(); ++i) {
				const text_append_proto& p = ch.text_append_protos[i];
				out << pre << " " << i << (p.assign ? " assign" : " compound") << " sym=" << symidx(ch, p.symbol) << " slot=" << u(p.slot) << " flags=" << p.store_flags << " reads=" << u(p.reads_ip) << " pieces=[";
				for (const auto& o : p.pieces) { out << operand(ch, o) << " "; }
				out << "]";
				if (p.joins_text) { out << " joins_text"; }
				if (!p.formats.empty()) {
					out << " formats=[";
					for (const uint32_t row : p.formats) { out << row << " "; }
					out << "]";
				}
				out << "\n";
			}
			if (!ch.splice_formats.empty()) {
				out << pre << "splice_formats " << ch.splice_formats.size() << "\n";
				for (size_t i = 0; i < ch.splice_formats.size(); ++i) { out << pre << " " << i + 1 << " ':" << ch.splice_formats[i].raw << "'\n"; }
			}
			if (!ch.member_this_symbols.empty()) {
				std::vector<std::pair<uint32_t, uint32_t>> rows(ch.member_this_symbols.begin(), ch.member_this_symbols.end());
				std::sort(rows.begin(), rows.end());
				out << pre << "member_this_symbols";
				for (const auto& r : rows) { out << " " << r.first << "=" << symidx(ch, r.second); }
				out << "\n";
			}
			out << pre << "member_path_protos " << ch.member_path_protos.size() << "\n";
			for (size_t i = 0; i < ch.member_path_protos.size(); ++i) {
				const member_path_proto& p = ch.member_path_protos[i];
				out << pre << " " << i << " root=" << u(p.root_slot) << " links=";
				for (const auto& l : p.links) { out << (l.subscript ? "[" + operand(ch, l.index) + " flags=" + std::to_string(l.index_flags) + "]" : std::string(".")); }
				out << "\n";
			}
			if (!ch.yield_sites.empty()) {
				out << pre << "yield_sites " << ch.yield_sites.size() << "\n";
				for (const chunk::yield_site& s : ch.yield_sites) {
					out << pre << " " << u(s.site) << " ip=" << u(s.ip) << " steps=";
					for (const chunk::resume_step& step : s.steps) { out << static_cast<int>(step.what) << "@" << u(step.ip) << " "; }
					out << "\n";
				}
			}
			for (size_t i = 0; i < ch.param_default_chunks.size(); ++i) {
				if (ch.param_default_chunks[i]) { write(*ch.param_default_chunks[i], label + ".default" + std::to_string(i), depth + 1); }
			}
			for (size_t i = 0; i < ch.closure_protos.size(); ++i) {
				if (ch.closure_protos[i].body_chunk) { write(*ch.closure_protos[i].body_chunk, label + ".closure" + std::to_string(i), depth + 1); }
			}
			out << pre << "end " << label << "\n";
		}
	};

} // namespace

std::string chunk_manifest(const chunk& ch, const string_symbolizer* symbolizer) {
	manifest_writer w;
	w.sym = symbolizer;
	w.write(ch, "root", 0);
	return w.out.str();
}

} // namespace jai::vm
