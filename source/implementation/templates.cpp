// HTML templates (docs/site/guide/19-templates.html, detail/template_library.hpp): the web::html value, the splice and join
// builtins a template body desugars to, template(...)'s run-time path, and untrusted_template's evaluator. The evaluator walks
// the parsed body itself: every operation it runs is listed here, so an untrusted template reaches no global, no function,
// no host binding and no script code.

#include <jaiscript/detail/template_library.hpp>
#include <jaiscript/detail/load_collector.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/core/execution_backend.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <jaiscript/detail/ast.hpp>
#include <jaiscript/detail/lexer.hpp>
#include <jaiscript/detail/parser.hpp>
#include <jaiscript/detail/string_symbolizer.hpp>
#include <jaiscript/detail/format_spec.hpp>
#include <jaiscript/detail/value_text.hpp>
#include <jaiscript/detail/truthiness.hpp>
#include <jaiscript/detail/builtin_methods.hpp>
#include <jaiscript/detail/scalar_ops.hpp>
#include <jaiscript/detail/char_promotion.hpp>
#include <jaiscript/detail/string_join.hpp>
#include <jaiscript/detail/utf8_operands.hpp>
#include <jaiscript/detail/math_intrinsics.hpp>
#include <jaiscript/detail/math_values.hpp>
#include <jaiscript/detail/structural_equality.hpp>
#include <jaiscript/detail/native_stack.hpp>
#include <jaiscript/detail/execution_limits.hpp>
#include <jaiscript/detail/web_kernels.hpp>
#include <jaiscript/detail/class_runtime.hpp>
#include <jaiscript/detail/in_place_result.hpp>
#include <jaiscript/core/script_namespace.hpp>
#include <jaiscript/detail/environment.hpp>

#include <cctype>
#include <filesystem>
#include <iterator>
#include <memory>
#include <optional>
#include <unordered_map>

namespace jai::detail::template_library {

namespace {

	using R = checked_result<script_value>;

	// web::html: text a template made, spliced as it is
	struct html_text {
		std::string text;
		bool untrusted_safe = false;   // web::attr's text an untrusted render made: its own splice writes it as it is
		std::string to_string() const { return text; }
	};

	struct untrusted_program {
		expression_ptr body;   // its names view the symbolizer: the tree needs nothing of the tokens it was parsed from
	};

	// each stamp here is the one the engine's loader gave the text it stands for (detail/source_loading.hpp)
	struct untrusted_file_entry {
		std::string content;
		bool loaded = false;
		uint64_t mtime = 0, size = 0;
		int64_t next_check = 0;
		bool failed = false;
		uint64_t failed_mtime = 0, failed_size = 0;
	};

	struct dynamic_entry {
		std::optional<script_value> function;
		std::string unit;
		std::string source;
		int64_t next_check = 0;
		bool failed = false;
		std::vector<source_stamp> failed_files;   // what the failing load read: the failure stands until one of them moves
	};

	struct library {
		engine* eng = nullptr;
		uint64_t html_type = 0;
		const class_definition* html_class = nullptr;
		uint64_t joiner = 0, splice = 0, raw = 0, format_value = 0, args = 0;
		std::unordered_map<std::string, std::shared_ptr<const untrusted_program>> untrusted_programs;
		std::unordered_map<std::string, untrusted_file_entry> untrusted_files;
		std::unordered_map<std::string, dynamic_entry> dynamic_templates;
		std::unique_ptr<builtin_method_registries> methods;

		const html_text* as_html(const script_value& a_value) const {
			const script_value& v = a_value.deref();
			if (v.raw_storage_index() != script_value::TYPEID_OBJECT || v.is_shared_ptr_type()) { return nullptr; }
			auto instance = const_cast<script_value&>(v).get_class_instance();
			if (!instance || instance->get_class_definition() != html_class) { return nullptr; }
			return extract_cpp_object_ptr<html_text>(v, html_type);
		}
		script_value make_html(std::string a_text, bool a_untrusted_safe = false) const {
			return value_converter<html_text>::to(html_text{std::move(a_text), a_untrusted_safe}, eng);
		}
		R refused(std::string_view a_text) const {
			return R(make_error_code(runtime_error_code::invalid_operation), "{0}", engine_access::park_error_text(*eng, a_text));
		}
	};

	JAI_NOINLINE R refusal(const library& a_lib, std::string a_text) { return a_lib.refused(a_text); }

	// a map key reads with [], never a dot: the text the checker and both backends raise
	std::string map_member_text(std::string_view a_member) {
		return "map has no member '" + std::string(a_member) + "'; read the key as [\"" + std::string(a_member) + "\"]";
	}

	const char* kind_name(const script_value& v) {
		switch (v.raw_storage_index()) {
			case script_value::TYPEID_NULL: return "null";
			case script_value::TYPEID_INT: return "int";
			case script_value::TYPEID_FLOAT: return "float";
			case script_value::TYPEID_STRING: return "string";
			case script_value::TYPEID_UTF8_STRING: return "utf8_string";
			case script_value::TYPEID_CHAR: return "char";
			case script_value::TYPEID_BOOL: return "bool";
			case script_value::TYPEID_ARRAY: return "array";
			case script_value::TYPEID_MAP: return "map";
			case script_value::TYPEID_FUNCTION: return "function";
			default: return "object";
		}
	}

	// a lies inside dir: both canonical, dir's components a prefix of a's
	bool lies_inside(const std::filesystem::path& a_file, const std::filesystem::path& a_dir) {
		auto f = a_file.begin();
		for (auto d = a_dir.begin(); d != a_dir.end(); ++d, ++f) {
			if (d->empty()) { continue; }   // a trailing separator
			if (f == a_file.end() || *f != *d) { return false; }
		}
		return f != a_file.end();
	}

	// A path's re-check is due once the import window (engine::import_recheck_interval) has passed since the last
	bool check_due(engine& a_engine, int64_t& a_next) {
		const execution_limits& limits = engine_access::execution_limits(a_engine);
		const double interval = a_engine.import_recheck_interval();
		if (interval <= 0.0 || limits.sampled_now >= a_next) {
			a_next = limits.sampled_now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(interval)).count();
			return true;
		}
		return false;
	}

	// ------------------------------------------------------------------ splices

	// The display text a trusted splice shows: a spec formats as format_value does, anything else as to_string() shows it
	checked_result<std::string> trusted_text(const library& a_lib, const script_value& a_value, const std::string* a_spec) {
		if (!a_spec) { return a_lib.eng->text_of(a_value); }
		format_spec spec;
		if (!parse_format_spec(*a_spec, spec)) { return checked_result<std::string>(make_error_code(runtime_error_code::invalid_operation), "{0}", engine_access::park_error_text(*a_lib.eng, "unsupported format spec ':" + *a_spec + "'")); }
		if (!plain_text_value(a_value) && !format_spec_needs_number(spec)) {
			auto text = a_lib.eng->text_of(a_value);
			if (!text) { return text; }
			return format_value_with_spec(script_value(std::move(text.value()), a_lib.eng), spec, *a_spec);
		}
		return format_value_with_spec(a_value, spec, *a_spec);
	}

	// One splice appended to out: a web::html as it is (escaped too when `escape_html`), an array element by element, anything
	// else as its text, escaped
	JAI_NOINLINE checked_result<void> null_splice(const library& a_lib, const std::string& a_description) {
		return checked_result<void>(make_error_code(runtime_error_code::invalid_operation), "{0}", engine_access::park_error_text(*a_lib.eng, "a template splice is null: " + a_description));
	}

	template <class TextOf>
	checked_result<void> append_splice(const library& a_lib, const script_value& a_value, const std::string* a_spec, bool a_escape_html, std::string& a_out,
	                                   const std::string& a_description, TextOf&& a_text_of) {
		const script_value& v = a_value.deref();
		if (v.is_null()) { return null_splice(a_lib, a_description); }
		if (const html_text* h = a_lib.as_html(v)) {
			std::string text = h->text;
			if (a_spec) {
				format_spec spec;
				if (parse_format_spec(*a_spec, spec)) { text = format_value_with_spec(script_value(std::move(text), a_lib.eng), spec, *a_spec); }
			}
			if (a_escape_html && !h->untrusted_safe) { stdlib::web_text_detail::append_html_escaped(text, a_out); } else { a_out += text; }
			return {};
		}
		if (v.raw_storage_index() == script_value::TYPEID_ARRAY) {
			for (const script_value& element : v.unchecked_array_node()->materialize_values(a_lib.eng)) {
				auto appended = append_splice(a_lib, element, a_spec, a_escape_html, a_out, a_description, a_text_of);
				if (!appended) { return appended; }
			}
			return {};
		}
		auto text = a_text_of(v, a_spec);
		if (!text) { return text.error_value(); }
		stdlib::web_text_detail::append_html_escaped(text.value(), a_out);
		return {};
	}

	// ------------------------------------------------------------------ the untrusted rules

	// The ids the rules name
	struct library_view_ids {
		uint64_t joiner = 0, splice = 0, format_value = 0, splice_formatter = 0, args = 0, raw = 0;
		uint64_t string_ns = 0, array_ns = 0, map_ns = 0, web_ns = 0;
		uint64_t text = 0, finish = 0, buffer = 0;   // a code template's text run, its result (raw over its buffer) and its buffer (parser::template_code_body)
		explicit library_view_ids(string_symbolizer& a_symbols)
			: joiner(a_symbols.intern(k_joiner)), splice(a_symbols.intern(k_splice)), format_value(a_symbols.intern("format_value")),
			  splice_formatter(a_symbols.intern(detail::k_splice_formatter)),
			  args(a_symbols.intern("args")), raw(a_symbols.intern("raw")), string_ns(a_symbols.intern("string")), array_ns(a_symbols.intern("array")),
			  map_ns(a_symbols.intern("map")), web_ns(a_symbols.intern("web")), text(a_symbols.intern(k_text)), finish(a_symbols.intern(k_raw)), buffer(a_symbols.intern("template_text#")) {}
		// string::f, array::f, map::f, web::attr and web::classes: the engine's builtins over copies, the only names past args an
		// untrusted template reaches
		bool builtin_namespace(const member_expr* a_member) const {
			if (!a_member->is_static || !a_member->object || a_member->object->get_type() != node_type::identifier_expr) { return false; }
			const auto* base = static_cast<const identifier_expr*>(a_member->object.get());
			if (!base->binding.global_qualified) { return false; }
			if (base->symbol_id == web_ns) { return a_member->member == "attr" || a_member->member == "classes"; }
			return base->symbol_id == string_ns || base->symbol_id == array_ns || base->symbol_id == map_ns;
		}
	};

	bool internal_callee(const library_view_ids& a_ids, uint64_t a_id) {
		return a_id == a_ids.joiner || a_id == a_ids.splice || a_id == a_ids.format_value || a_id == a_ids.splice_formatter || a_id == a_ids.text;
	}

	// A template with code lines: the immediately called lambda the parser made, whose body declares the text buffer first (a name
	// no template spells)
	const block_stmt* code_body(const library_view_ids& a_ids, const expression* a_body) {
		if (!a_body || a_body->get_type() != node_type::call_expr) { return nullptr; }
		const auto* call = static_cast<const call_expr*>(a_body);
		if (!call->arguments.empty() || !call->callee || call->callee->get_type() != node_type::lambda_expr) { return nullptr; }
		const auto* lambda = static_cast<const lambda_expr*>(call->callee.get());
		if (!lambda->parameters.empty() || !lambda->body || lambda->body->get_type() != node_type::block_stmt) { return nullptr; }
		const auto* block = static_cast<const block_stmt*>(lambda->body.get());
		if (block->declarations.empty() || !block->declarations[0] || block->declarations[0]->get_type() != node_type::variable_decl) { return nullptr; }
		return static_cast<const variable_decl&>(*block->declarations[0]).name_id == a_ids.buffer ? block : nullptr;
	}

	// `buffer += text(buffer, parts...)`: the run of text a code template writes; its call, or null
	const call_expr* text_run(const library_view_ids& a_ids, const statement* a_statement) {
		if (!a_statement || a_statement->get_type() != node_type::expression_stmt) { return nullptr; }
		const expression* e = static_cast<const expression_stmt*>(a_statement)->expression.get();
		if (!e || e->get_type() != node_type::assignment_expr) { return nullptr; }
		const auto* a = static_cast<const assignment_expr*>(e);
		if (a->op.type != token_type::plus_equal || !a->target || a->target->get_type() != node_type::identifier_expr ||
			static_cast<const identifier_expr*>(a->target.get())->symbol_id != a_ids.buffer) { return nullptr; }
		if (!a->value || a->value->get_type() != node_type::call_expr) { return nullptr; }
		const auto* call = static_cast<const call_expr*>(a->value.get());
		if (!call->callee || call->callee->get_type() != node_type::identifier_expr || static_cast<const identifier_expr*>(call->callee.get())->symbol_id != a_ids.text ||
			call->arguments.empty()) { return nullptr; }
		return call;
	}

	// `return finish(buffer);`: a code template's last statement
	bool finish_return(const library_view_ids& a_ids, const statement* a_statement) {
		if (!a_statement || a_statement->get_type() != node_type::return_stmt) { return false; }
		const expression* v = static_cast<const return_stmt*>(a_statement)->value.get();
		if (!v || v->get_type() != node_type::call_expr) { return false; }
		const expression* callee = static_cast<const call_expr*>(v)->callee.get();
		return callee && callee->get_type() == node_type::identifier_expr && static_cast<const identifier_expr*>(callee)->symbol_id == a_ids.finish;
	}

	// A lambda's one-expression body (an arrow function's, or a block holding one return): null when the body is more
	const expression* lambda_value(const lambda_expr& a_lambda) {
		if (!a_lambda.body || a_lambda.body->get_type() != node_type::block_stmt) { return nullptr; }
		const auto& block = static_cast<const block_stmt&>(*a_lambda.body);
		if (block.declarations.size() != 1 || !block.declarations[0] || block.declarations[0]->get_type() != node_type::statement_decl) { return nullptr; }
		const auto& stmt = static_cast<const statement_decl&>(*block.declarations[0]).statement;
		if (!stmt || stmt->get_type() != node_type::return_stmt) { return nullptr; }
		return static_cast<const return_stmt&>(*stmt).value.get();
	}

	// var or auto, a reference to either included: the declarations an untrusted template's code may make
	bool untyped_declaration(const type_info* a_type) {
		if (a_type && a_type->is_reference()) { a_type = a_type->type_params.empty() ? nullptr : a_type->type_params[0].get(); }
		return !a_type || a_type->base_type == script_value_type::jai_any_type;
	}

	class rule_walk {
	public:
		rule_walk(string_symbolizer& a_symbols, std::vector<violation>& a_out) : ids_(a_symbols), out_(a_out) {}

		void walk(const expression* e) {
			if (!e) { return; }
			stack_.guard(e->location);
			switch (e->get_type()) {
				case node_type::literal_expr:
					return;
				case node_type::identifier_expr: {
					const auto* id = static_cast<const identifier_expr*>(e);
					if (id->binding.global_qualified) {
						if (id->symbol_id == ids_.raw) { refuse(e, "raw() is not allowed in an untrusted template: its output is always escaped"); }
						else { refuse(e, "an untrusted template sees only args: '" + std::string(id->name) + "' is not available"); }
					}
					return;
				}
				case node_type::binary_expr: {
					const auto* b = static_cast<const binary_expr*>(e);
					walk(b->left.get());
					walk(b->right.get());
					return;
				}
				case node_type::unary_expr: {
					const auto* u = static_cast<const unary_expr*>(e);
					const token_type op = u->op.type;
					if (op != token_type::bang && op != token_type::minus && op != token_type::plus && op != token_type::tilde) {
						refuse(e, "an untrusted template does not assign: '" + std::string(u->op.lexeme) + "' is not allowed");
						return;
					}
					walk(u->operand.get());
					return;
				}
				case node_type::ternary_expr: {
					const auto* t = static_cast<const ternary_expr*>(e);
					walk(t->condition.get());
					walk(t->then_expression.get());
					walk(t->else_expression.get());
					return;
				}
				case node_type::array_literal_expr:
					for (const auto& element : static_cast<const array_literal_expr*>(e)->elements) { walk(element.get()); }
					return;
				case node_type::map_literal_expr:
					for (const auto& [key, value] : static_cast<const map_literal_expr*>(e)->entries) { walk(key.get()); walk(value.get()); }
					return;
				case node_type::member_expr: {
					const auto* m = static_cast<const member_expr*>(e);
					if (m->is_static && ids_.builtin_namespace(m)) { return; }
					if (m->is_static) { refuse(e, "an untrusted template sees only args: '::" + std::string(m->member) + "' is not available"); return; }
					if (m->object && m->object->get_type() == node_type::identifier_expr && args_shadowed_ == 0) {
						const auto* base = static_cast<const identifier_expr*>(m->object.get());
						if (!base->binding.global_qualified && base->symbol_id == ids_.args) { refuse(e, map_member_text(m->member)); return; }
					}
					walk(m->object.get());
					return;
				}
				case node_type::call_expr: {
					const auto* c = static_cast<const call_expr*>(e);
					const expression* callee = c->callee.get();
					if (callee->get_type() == node_type::identifier_expr) {
						const auto* id = static_cast<const identifier_expr*>(callee);
						if (id->binding.global_qualified && internal_callee(ids_, id->symbol_id)) {
							if (id->symbol_id == ids_.splice && c->arguments.size() == 3 && c->arguments[0]->get_type() == node_type::literal_expr &&
								static_cast<const literal_expr*>(c->arguments[0].get())->value.raw_storage_index() == script_value::TYPEID_NULL &&
								c->arguments[2]->get_type() == node_type::literal_expr) {
								refuse(c->arguments[0].get(), "a template splice is null: " + std::string(static_cast<const literal_expr*>(c->arguments[2].get())->value.unchecked_as_string()));
								return;
							}
							for (const auto& a : c->arguments) { walk(a.get()); }
							return;
						}
						if (id->symbol_id == ids_.raw && id->binding.global_qualified) { refuse(e, "raw() is not allowed in an untrusted template: its output is always escaped"); return; }
						if (id->binding.global_qualified) {
							refuse(e, "an untrusted template calls only built-in methods and the string::, array::, map::, web::attr and web::classes functions: '" + std::string(id->name) + "(...)' is not allowed");
							return;
						}
						refuse(e, "an untrusted template does not call function values: '" + std::string(id->name) + "(...)' is not allowed");
						return;
					}
					if (callee->get_type() == node_type::member_expr && !static_cast<const member_expr*>(callee)->is_static) {
						walk(static_cast<const member_expr*>(callee)->object.get());
						for (const auto& a : c->arguments) { walk(a.get()); }
						return;
					}
					if (callee->get_type() == node_type::member_expr && ids_.builtin_namespace(static_cast<const member_expr*>(callee))) {
						for (const auto& a : c->arguments) { walk(a.get()); }
						return;
					}
					if (callee->get_type() == node_type::member_expr) {
						refuse(e, "an untrusted template calls only built-in methods and the string::, array::, map::, web::attr and web::classes functions: '" + std::string(static_cast<const member_expr*>(callee)->member) + "(...)' is not allowed");
						return;
					}
					if (const block_stmt* body = code_body(ids_, e)) {
						walk_code(*body);
						return;
					}
					refuse(e, "an untrusted template does not call function values");
					return;
				}
				case node_type::lambda_expr: {
					const auto* l = static_cast<const lambda_expr*>(e);
					for (const auto& p : l->parameters) {
						if (p.is_reference || p.default_value || (p.type && p.type->base_type != script_value_type::jai_any_type)) {
							refuse(e, "an untrusted template's lambda takes plain parameter names");
							return;
						}
					}
					if (!l->captures.empty()) { refuse(e, "an untrusted template's lambda takes plain parameter names"); return; }
					const expression* value = lambda_value(*l);
					if (!value) { refuse(e, "an untrusted template's lambda is one expression (x => expr)"); return; }
					const bool shadows = std::any_of(l->parameters.begin(), l->parameters.end(), [](const parameter& p) { return p.name == "args"; });
					args_shadowed_ += shadows;
					walk(value);
					args_shadowed_ -= shadows;
					return;
				}
				default:
					refuse(e, std::string("an untrusted template is one expression over args: ") + construct_name(e->get_type()) + " is not allowed");
					return;
			}
		}

		// A code template's statements: declarations, if / else and for over a value, and its text runs
		void walk_code(const block_stmt& a_block) {
			stack_.guard(a_block.location);
			for (const auto& d : a_block.declarations) {
				if (!d) { continue; }
				switch (d->get_type()) {
					case node_type::variable_decl: {
						const auto& v = static_cast<const variable_decl&>(*d);
						if (v.name_id == ids_.buffer) { continue; }
						if (v.name_id == ids_.args) { refuse_at(v.location, "an untrusted template's code cannot declare 'args'"); continue; }
						if (!untyped_declaration(v.type.get())) {
							refuse_at(v.location, "an untrusted template declares with var or auto: '" + std::string(v.name) + "' is not allowed");
							continue;
						}
						if (!v.initializer || v.default_initialized) {
							refuse_at(v.location, "an untrusted template's declaration takes a value: '" + std::string(v.name) + "' is not allowed");
							continue;
						}
						walk(v.initializer.get());
						continue;
					}
					case node_type::statement_decl:
						walk_statement(static_cast<const statement_decl&>(*d).statement.get());
						continue;
					case node_type::function_decl:
						refuse_at(d->location, "an untrusted template declares no function: '" + std::string(static_cast<const function_decl&>(*d).name) + "' is not allowed");
						continue;
					case node_type::expression_decl: {
						const expression* e = static_cast<const expression_decl&>(*d).expression.get();
						refuse_at(d->location, e && e->get_type() == node_type::assignment_expr ? "an untrusted template does not assign"
						                                                                      : "an untrusted template's code is declarations, if, else and for over a value");
						continue;
					}
					default:
						refuse_at(d->location, "an untrusted template's code is declarations, if, else and for over a value");
						continue;
				}
			}
		}

		void walk_statement(const statement* s) {
			if (!s) { return; }
			stack_.guard(s->location);
			if (const call_expr* run = text_run(ids_, s)) {
				for (size_t i = 1; i < run->arguments.size(); ++i) { walk(run->arguments[i].get()); }
				return;
			}
			switch (s->get_type()) {
				case node_type::block_stmt:
					walk_code(static_cast<const block_stmt&>(*s));
					return;
				case node_type::if_stmt: {
					const auto* i = static_cast<const if_stmt*>(s);
					walk(i->condition.get());
					walk_statement(i->then_statement.get());
					walk_statement(i->else_statement.get());
					return;
				}
				case node_type::range_for_stmt: {
					const auto* r = static_cast<const range_for_stmt*>(s);
					if (r->variable_name_id == ids_.args) { refuse_at(r->location, "an untrusted template's code cannot declare 'args'"); return; }
					if (!untyped_declaration(r->element_type.get())) {
						refuse_at(r->location, "an untrusted template declares with var or auto: '" + std::string(r->variable_name) + "' is not allowed");
						return;
					}
					walk(r->container.get());
					walk_statement(r->body.get());
					return;
				}
				case node_type::return_stmt:
					if (!finish_return(ids_, s)) { refuse_at(s->location, "an untrusted template's code does not return"); }
					return;
				case node_type::while_stmt:
					refuse_at(s->location, "an untrusted template loops only with a for over a value: 'while' is not allowed");
					return;
				case node_type::for_stmt:
					refuse_at(s->location, "an untrusted template loops only with a for over a value: a C-style 'for' is not allowed");
					return;
				case node_type::expression_stmt: {
					const expression* e = static_cast<const expression_stmt*>(s)->expression.get();
					if (e && e->get_type() == node_type::assignment_expr) { refuse_at(s->location, "an untrusted template does not assign"); return; }
					refuse_at(s->location, "an untrusted template's code is declarations, if, else and for over a value");
					return;
				}
				default:
					refuse_at(s->location, "an untrusted template's code is declarations, if, else and for over a value");
					return;
			}
		}

	private:
		library_view_ids ids_;
		int args_shadowed_ = 0;   // inside a lambda with a parameter named args: that name is not the template's map
		std::vector<violation>& out_;
		native_stack_mark stack_;

		static const char* construct_name(node_type t) {
			switch (t) {
				case node_type::assignment_expr: return "an assignment";
				case node_type::new_expr: return "'new'";
				case node_type::this_expr: return "'this'";
				case node_type::super_expr: return "'super'";
				case node_type::throw_expr: return "'throw'";
				case node_type::yield_expr: return "'yield'";
				case node_type::include_expr: return "'include'";
				case node_type::import_expr: return "'import'";
				case node_type::cast_expr: return "a cast";
				default: return "this expression";
			}
		}
		void refuse(const expression* e, std::string a_message) { out_.push_back({e->location, std::move(a_message)}); }
		void refuse_at(const source_location& a_at, std::string a_message) { out_.push_back({a_at, std::move(a_message)}); }
	};

	// ------------------------------------------------------------------ the untrusted evaluator

	struct sandbox_lambda;

	class untrusted_render {
	public:
		untrusted_render(library& a_lib, const std::shared_ptr<const untrusted_program>& a_program)
			: lib_(a_lib), eng_(a_lib.eng), program_(a_program), limits_(engine_access::execution_limits(*a_lib.eng)),
			  ids_(*engine_access::get_symbolizer(*a_lib.eng)), limit_(limits_.untrusted_template_output_limit), step_limit_(limits_.untrusted_template_step_limit) {}
		~untrusted_render() { *alive_ = false; }
		untrusted_render(const untrusted_render&) = delete;
		untrusted_render& operator=(const untrusted_render&) = delete;
		const std::shared_ptr<bool>& alive() const { return alive_; }

		R render(script_value a_args) {
			data_has_objects_ = holds_object(a_args);
			names_.push_back({ids_.args, std::move(a_args)});
			try {
				if (const block_stmt* code = code_body(ids_, program_->body.get())) { return run_code(*code); }
				return eval(program_->body.get());
			} catch (const nesting_exhausted&) {
				return lib_.refused(k_nesting_too_deep);
			} catch (const std::exception& e) {
				return lib_.refused(e.what());
			}
		}

		R call_lambda(const lambda_expr& a_lambda, const std::vector<std::pair<uint64_t, script_value>>& a_closure, const std::vector<script_value>& a_args) {
			auto saved = std::move(names_);
			names_ = a_closure;
			for (size_t i = 0; i < a_lambda.parameters.size(); ++i) {
				names_.push_back({a_lambda.parameters[i].symbol_id != UINT64_MAX ? a_lambda.parameters[i].symbol_id : symbols().intern(a_lambda.parameters[i].name),
				                  i < a_args.size() ? script_value(a_args[i].deref()) : script_value(std::monostate{}, eng_)});
			}
			R result = eval(lambda_value(a_lambda));
			names_ = std::move(saved);
			return result;
		}

		size_t output() const { return output_; }

	private:
		library& lib_;
		engine* eng_;
		std::shared_ptr<const untrusted_program> program_;
		execution_limits& limits_;
		library_view_ids ids_;
		std::vector<std::pair<uint64_t, script_value>> names_;
		size_t output_ = 0;
		size_t limit_ = 0;   // the limit when the render started: a host change applies to the next render
		size_t step_limit_ = 0;
		size_t steps_ = 0;
		std::string code_out_;   // a code template's text, written run by run
		uint32_t ticks_ = 0;
		bool data_has_objects_ = false;
		native_stack_mark stack_;
		std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);

		string_symbolizer& symbols() const { return *engine_access::get_symbolizer(*eng_); }
		script_value null_value() const { return script_value(std::monostate{}, eng_); }

		// Values that could run code through a built-in: class instances, host objects, handles, functions this render did not make
		static bool object_like(const script_value& v);
		static bool holds_object(const script_value& a_value) {
			std::vector<script_value> pending{a_value};
			while (!pending.empty()) {
				script_value v = pending.back().deref();
				pending.pop_back();
				if (object_like(v)) { return true; }
				if (v.raw_storage_index() == script_value::TYPEID_ARRAY) {
					for (const script_value& e : v.unchecked_array_node()->materialize_values(v.payload_engine())) { pending.push_back(e); }
				} else if (v.raw_storage_index() == script_value::TYPEID_MAP) {
					for (const auto& [k, e] : v.as_map()) { pending.push_back(k); pending.push_back(e); }
				}
			}
			return false;
		}

		checked_result<void> budget() {
			if (++ticks_ < 1024 && !limits_.memory_tripped()) [[likely]] { return {}; }
			steps_ += ticks_;
			ticks_ = 0;
			if (limits_.memory_tripped()) { return raise_memory_cap(limits_); }
			if (step_limit_ != 0 && steps_ > step_limit_) { return step_limit().error_value(); }
			const auto now = std::chrono::steady_clock::now();
			limits_.note_clock_sample(now);
			if (limits_.step_budget_spent()) { limits_.terminal_error = true; return raise_execution_budget(limits_); }
			if (execution_backend* backend = engine_access::get_execution_backend(*eng_)) {
				const auto deadline = backend->execution_deadline();
				if (deadline != std::chrono::steady_clock::time_point{} && now >= deadline) {
					limits_.terminal_error = true;
					return raise_execution_budget(limits_);
				}
			}
			return {};
		}

		R refuse_object(std::string_view a_what) const {
			return refusal(lib_, "an untrusted template does not " + std::string(a_what) + " a class instance, a host object or a function: its code could run");
		}

		R literal(const literal_expr* a_literal) const {
			const auto& storage = a_literal->value.get_storage();
			switch (storage.index()) {
				case 1: return script_value(storage.get<script_int>(), eng_);
				case 2: return script_value(storage.get<script_float>(), eng_);
				case 3: return script_value(std::string(a_literal->value.unchecked_as_string()), eng_);
				case 4: return script_value(storage.get<script_char>(), eng_);
				case 5: return script_value(storage.get<script_bool>(), eng_);
				default: return null_value();
			}
		}

		R eval(const expression* e);
		R run_code(const block_stmt& a_body);
		checked_result<void> exec_block(const block_stmt& a_block, std::optional<script_value>& a_result);
		checked_result<void> exec_statement(const statement* s, std::optional<script_value>& a_result);
		R step_limit() const;
		R eval_call(const call_expr* c);
		R eval_member(const member_expr* m);
		R eval_index(const script_value& a_container, const script_value& a_key);
		R eval_binary(const binary_expr* b);
		R eval_unary(const unary_expr* u);
		R join(const call_expr* c);
		R output_limit() const;
		R splice(const call_expr* c);
		R arithmetic(token_type a_op, const script_value& a_left, const script_value& a_right, bool a_joins_text);
		R compare(token_type a_op, const script_value& a_left, const script_value& a_right);
		R method(const script_value& a_receiver, const member_expr* a_callee, std::vector<script_value> a_args);
		R namespace_call(const call_expr* c, const member_expr* a_callee);
		const script_value* builtin_namespace_value(const member_expr* a_member) const;
		checked_result<std::string> plain_text(const script_value& v, const std::string* a_spec);
		bool counts(size_t a_bytes) {
			output_ += a_bytes;
			return limit_ == 0 || output_ <= limit_;
		}
	};

	// An untrusted template's lambda: a host function only its render runs, holding the names it closed over
	struct sandbox_lambda {
		untrusted_render* render = nullptr;
		std::shared_ptr<bool> alive;
		std::shared_ptr<const untrusted_program> program;
		const lambda_expr* lambda = nullptr;
		std::shared_ptr<std::vector<std::pair<uint64_t, script_value>>> closure;
		R operator()(const std::vector<script_value>& a_args) const;
	};

	R sandbox_lambda::operator()(const std::vector<script_value>& a_args) const {
		if (!*alive) { return R(make_error_code(runtime_error_code::invalid_operation), "an untrusted template's lambda runs only inside its render"); }
		return render->call_lambda(*lambda, *closure, a_args);
	}

	bool untrusted_render::object_like(const script_value& v) {
		switch (v.raw_storage_index()) {
			case script_value::TYPEID_OBJECT:
			case script_value::TYPEID_WEAK_PTR:
			case script_value::TYPEID_CPP_BOUND:
			case script_value::TYPEID_PARALLEL_BORROW:
				return true;
			case script_value::TYPEID_FUNCTION:
				return v.unchecked_as_function().target<sandbox_lambda>() == nullptr;
			default:
				return false;
		}
	}

	checked_result<std::string> untrusted_render::plain_text(const script_value& v, const std::string* a_spec) {
		if (holds_object(v)) {
			return checked_result<std::string>(make_error_code(runtime_error_code::invalid_operation), "{0}",
				engine_access::park_error_text(*eng_, "an untrusted template does not splice a class instance, a host object or a function: its code could run"));
		}
		if (a_spec) {
			format_spec spec;
			if (!parse_format_spec(*a_spec, spec)) {
				return checked_result<std::string>(make_error_code(runtime_error_code::invalid_operation), "{0}", engine_access::park_error_text(*eng_, "unsupported format spec ':" + *a_spec + "'"));
			}
			if (!plain_text_value(v) && !format_spec_needs_number(spec)) {
				auto text = value_text(v, own_text_hook{});
				if (!text) { return text; }
				return format_value_with_spec(script_value(std::move(text.value()), eng_), spec, *a_spec);
			}
			return format_value_with_spec(v, spec, *a_spec);
		}
		if (plain_text_value(v)) { return v.to_string(); }
		return value_text(v, own_text_hook{});
	}

	R untrusted_render::eval(const expression* e) {
		stack_.guard(e->location);
		if (auto spent = budget(); !spent) { return spent.error_value(); }
		switch (e->get_type()) {
			case node_type::literal_expr: return literal(static_cast<const literal_expr*>(e));
			case node_type::identifier_expr: {
				const auto* id = static_cast<const identifier_expr*>(e);
				for (size_t i = names_.size(); i-- > 0;) {
					if (names_[i].first == id->symbol_id) { return names_[i].second; }
				}
				return refusal(lib_, "an untrusted template sees only args: '" + std::string(id->name) + "' is not available");
			}
			case node_type::binary_expr: return eval_binary(static_cast<const binary_expr*>(e));
			case node_type::unary_expr: return eval_unary(static_cast<const unary_expr*>(e));
			case node_type::ternary_expr: {
				const auto* t = static_cast<const ternary_expr*>(e);
				auto condition = eval(t->condition.get());
				if (!condition) { return condition; }
				if (object_like(condition.value().deref())) { return refuse_object("test"); }
				const bool holds = template_truthy_of(condition.value());
				return eval(holds ? t->then_expression.get() : t->else_expression.get());
			}
			case node_type::array_literal_expr: {
				script_value result = script_value::make_array(nullptr, eng_);
				for (const auto& element : static_cast<const array_literal_expr*>(e)->elements) {
					auto v = eval(element.get());
					if (!v) { return v; }
					result.unchecked_get_array_storage()->push(v.value().deref().clone_element());
				}
				return result;
			}
			case node_type::map_literal_expr: {
				script_value result = script_value::make_map(nullptr, nullptr, eng_);
				for (const auto& [key_expr, value_expr] : static_cast<const map_literal_expr*>(e)->entries) {
					auto key = eval(key_expr.get());
					if (!key) { return key; }
					auto value = eval(value_expr.get());
					if (!value) { return value; }
					if (object_like(key.value().deref())) { return refuse_object("key a map by"); }
					result.as_map()[key.value().deref()] = value.value().deref().clone_element();
				}
				return result;
			}
			case node_type::member_expr: return eval_member(static_cast<const member_expr*>(e));
			case node_type::call_expr: return eval_call(static_cast<const call_expr*>(e));
			case node_type::lambda_expr: {
				sandbox_lambda fn;
				fn.render = this;
				fn.alive = alive_;
				fn.program = program_;
				fn.lambda = static_cast<const lambda_expr*>(e);
				fn.closure = std::make_shared<std::vector<std::pair<uint64_t, script_value>>>(names_);
				return script_value::make_function(script_function(std::move(fn)), eng_);
			}
			default:
				return refusal(lib_, "an untrusted template is one expression over args");
		}
	}

	R untrusted_render::eval_unary(const unary_expr* u) {
		auto operand = eval(u->operand.get());
		if (!operand) { return operand; }
		const script_value v = operand.value().deref();
		if (object_like(v)) { return refuse_object("apply an operator to"); }
		switch (u->op.type) {
			case token_type::bang: return script_value(!template_truthy_of(v), eng_);
			case token_type::plus: return v;
			case token_type::minus:
				if (v.raw_storage_index() == script_value::TYPEID_INT) {
					script_int out;
					if (!ints::try_sub(script_int(0), v.unchecked_as_int(), out)) { return R(make_error_code(runtime_error_code::invalid_numeric_operand), math::negate_overflow_text); }
					return script_value(out, eng_);
				}
				if (v.raw_storage_index() == script_value::TYPEID_FLOAT) { return script_value(-v.unchecked_as_float(), eng_); }
				return R(make_error_code(runtime_error_code::type_mismatch), "Invalid operand for unary - operator");
			default:
				if (v.raw_storage_index() == script_value::TYPEID_INT) { return script_value(~v.unchecked_as_int(), eng_); }
				return R(make_error_code(runtime_error_code::type_mismatch), "Invalid operand for ~ operator");
		}
	}

	R untrusted_render::eval_binary(const binary_expr* b) {
		const token_type op = b->op.type;
		auto left = eval(b->left.get());
		if (!left) { return left; }
		if (op == token_type::ampersand_ampersand || op == token_type::pipe_pipe) {
			const script_value l = left.value().deref();
			if (object_like(l)) { return refuse_object("test"); }
			const bool lt = template_truthy_of(l);
			if (op == token_type::ampersand_ampersand ? !lt : lt) { return script_value(lt, eng_); }
			auto right = eval(b->right.get());
			if (!right) { return right; }
			const script_value r = right.value().deref();
			if (object_like(r)) { return refuse_object("test"); }
			return script_value(template_truthy_of(r), eng_);
		}
		if (op == token_type::question_question) {
			if (!left.value().deref().is_null()) { return left; }
			return eval(b->right.get());
		}
		auto right = eval(b->right.get());
		if (!right) { return right; }
		if (op == token_type::left_bracket) { return eval_index(left.value().deref(), right.value().deref()); }
		const script_value l = left.value().deref(), r = right.value().deref();
		if (holds_object(l) || holds_object(r)) { return refuse_object("apply an operator to"); }
		switch (op) {
			case token_type::plus: case token_type::minus: case token_type::star: case token_type::slash: case token_type::percent:
				return arithmetic(op, l, r, b->op.joins_text);
			case token_type::less: case token_type::less_equal: case token_type::greater: case token_type::greater_equal:
			case token_type::equal_equal: case token_type::bang_equal:
				return compare(op, l, r);
			default:
				return refusal(lib_, "an untrusted template does not apply '" + std::string(b->op.lexeme) + "'");
		}
	}

	R untrusted_render::arithmetic(token_type a_op, const script_value& a_left, const script_value& a_right, bool a_joins_text) {
		script_value l = utf8_operands(a_left.raw_storage_index(), a_right.raw_storage_index()) ? utf8_unwrapped(a_left, eng_) : a_left;
		script_value r = utf8_operands(a_left.raw_storage_index(), a_right.raw_storage_index()) ? utf8_unwrapped(a_right, eng_) : a_right;
		if (char_operands_promote(l.raw_storage_index(), r.raw_storage_index())) { l = char_promoted(l, eng_); r = char_promoted(r, eng_); }
		const size_t li = l.raw_storage_index(), ri = r.raw_storage_index();
		if (li == script_value::TYPEID_INT && ri == script_value::TYPEID_INT) {
			script_int out;
			if (const auto fault = int_arith(a_op, l.unchecked_as_int(), r.unchecked_as_int(), out); fault != scalar_fault::none) { return scalar_fault_error<R>(a_op, fault); }
			return script_value(out, eng_);
		}
		const bool numeric = (li == script_value::TYPEID_INT || li == script_value::TYPEID_FLOAT) && (ri == script_value::TYPEID_INT || ri == script_value::TYPEID_FLOAT);
		if (numeric) {
			script_float out;
			const script_float lf = li == script_value::TYPEID_INT ? script_float(l.unchecked_as_int()) : l.unchecked_as_float();
			const script_float rf = ri == script_value::TYPEID_INT ? script_float(r.unchecked_as_int()) : r.unchecked_as_float();
			if (const auto fault = float_arith(a_op, lf, rf, out); fault != scalar_fault::none) { return scalar_fault_error<R>(a_op, fault); }
			return script_value(out, eng_);
		}
		if (a_op == token_type::plus && (li == script_value::TYPEID_STRING || ri == script_value::TYPEID_STRING)) {
			if (!a_joins_text && li != ri) {
				if (auto refused = string_join_refused(l, r, eng_)) { return *refused; }
			}
			auto lt = plain_text(l, nullptr);
			if (!lt) { return lt.error_value(); }
			auto rt = plain_text(r, nullptr);
			if (!rt) { return rt.error_value(); }
			std::string joined = std::move(lt.value());
			joined += rt.value();
			if (!limits_.memory_admits(sizeof(script_value) + joined.size())) [[unlikely]] { return raise_memory_cap(limits_); }
			script_value result(std::move(joined), eng_);
			return utf8_operands(a_left.raw_storage_index(), a_right.raw_storage_index()) ? utf8_rewrapped(R(std::move(result)), eng_) : R(std::move(result));
		}
		switch (a_op) {
			case token_type::plus: return R(make_error_code(runtime_error_code::type_mismatch), "Invalid operands for + operator");
			case token_type::minus: return R(make_error_code(runtime_error_code::type_mismatch), "Invalid operands for - operator");
			case token_type::star: return R(make_error_code(runtime_error_code::type_mismatch), "Invalid operands for * operator");
			case token_type::slash: return R(make_error_code(runtime_error_code::type_mismatch), "Invalid operands for / operator");
			default: return R(make_error_code(runtime_error_code::type_mismatch), "Invalid operands for % operator");
		}
	}

	R untrusted_render::compare(token_type a_op, const script_value& a_left, const script_value& a_right) {
		script_value l = utf8_operands(a_left.raw_storage_index(), a_right.raw_storage_index()) ? utf8_unwrapped(a_left, eng_) : a_left;
		script_value r = utf8_operands(a_left.raw_storage_index(), a_right.raw_storage_index()) ? utf8_unwrapped(a_right, eng_) : a_right;
		if (char_operands_promote(l.raw_storage_index(), r.raw_storage_index())) { l = char_promoted(l, eng_); r = char_promoted(r, eng_); }
		if (char_beside_string(l.raw_storage_index(), r.raw_storage_index())) { l = char_as_text(l, eng_); r = char_as_text(r, eng_); }
		const size_t li = l.raw_storage_index(), ri = r.raw_storage_index();
		const bool numeric = (li == script_value::TYPEID_INT || li == script_value::TYPEID_FLOAT) && (ri == script_value::TYPEID_INT || ri == script_value::TYPEID_FLOAT);
		if (a_op == token_type::equal_equal || a_op == token_type::bang_equal) {
			bool equal = false;
			if (li == script_value::TYPEID_INT && ri == script_value::TYPEID_INT) { equal = l.unchecked_as_int() == r.unchecked_as_int(); }
			else if (numeric) { equal = (li == script_value::TYPEID_INT ? script_float(l.unchecked_as_int()) : l.unchecked_as_float()) == (ri == script_value::TYPEID_INT ? script_float(r.unchecked_as_int()) : r.unchecked_as_float()); }
			else { equal = l == r; }
			return script_value(a_op == token_type::equal_equal ? equal : !equal, eng_);
		}
		auto ordered = [&](auto a, auto b) { return scalar_compare(a_op, a, b); };
		if (li == script_value::TYPEID_INT && ri == script_value::TYPEID_INT) { return script_value(ordered(l.unchecked_as_int(), r.unchecked_as_int()), eng_); }
		if (numeric) {
			return script_value(ordered(li == script_value::TYPEID_INT ? script_float(l.unchecked_as_int()) : l.unchecked_as_float(),
			                            ri == script_value::TYPEID_INT ? script_float(r.unchecked_as_int()) : r.unchecked_as_float()), eng_);
		}
		if (li == script_value::TYPEID_STRING && ri == script_value::TYPEID_STRING) { return script_value(ordered(l.unchecked_as_string(), r.unchecked_as_string()), eng_); }
		if (li == script_value::TYPEID_BOOL && ri == script_value::TYPEID_BOOL) { return script_value(ordered(l.unchecked_as_bool(), r.unchecked_as_bool()), eng_); }
		switch (a_op) {
			case token_type::less: return R(make_error_code(runtime_error_code::type_mismatch), "Invalid operands for < operator");
			case token_type::less_equal: return R(make_error_code(runtime_error_code::type_mismatch), "Invalid operands for <= operator");
			case token_type::greater: return R(make_error_code(runtime_error_code::type_mismatch), "Invalid operands for > operator");
			default: return R(make_error_code(runtime_error_code::type_mismatch), "Invalid operands for >= operator");
		}
	}

	R untrusted_render::eval_index(const script_value& a_container, const script_value& a_key) {
		if (object_like(a_container)) { return refuse_object("index"); }
		if (object_like(a_key)) { return refuse_object("index by"); }
		switch (a_container.raw_storage_index()) {
			case script_value::TYPEID_ARRAY: {
				if (a_key.raw_storage_index() != script_value::TYPEID_INT) { return R(make_error_code(runtime_error_code::invalid_index_type), "Array index must be an integer"); }
				const script_array* node = a_container.unchecked_array_node();
				const script_int i = a_key.unchecked_as_int();
				if (i < 0 || static_cast<uint64_t>(i) >= node->size()) {
					return refusal(lib_, "Array index " + std::to_string(i) + " out of bounds for array of size " + std::to_string(node->size()));
				}
				return node->get(static_cast<size_t>(i), eng_);
			}
			case script_value::TYPEID_MAP: {
				const auto& map = a_container.as_map();
				auto found = map.find(a_key);
				if (found == map.end()) { return map_key_missing_error(&symbols(), a_container.type_info_raw(), a_key); }
				if (auto refused = map_hit_key_refusal(&symbols(), a_container.type_info_raw(), found->first, a_key)) { return *refused; }
				return script_value(found->second.deref());
			}
			case script_value::TYPEID_STRING: {
				if (a_key.raw_storage_index() != script_value::TYPEID_INT) { return R(make_error_code(runtime_error_code::invalid_index_type), "String index must be an integer"); }
				const std::string& text = a_container.unchecked_as_string();
				const script_int i = a_key.unchecked_as_int();
				if (i < 0 || static_cast<uint64_t>(i) >= text.size()) {
					return refusal(lib_, "String index " + std::to_string(i) + " out of bounds for string of length " + std::to_string(text.size()));
				}
				return script_value(script_char(text[static_cast<size_t>(i)]), eng_);
			}
			default:
				return refusal(lib_, "an untrusted template indexes arrays, maps and strings");
		}
	}

	R untrusted_render::eval_member(const member_expr* m) {
		if (m->is_static) {
			const script_value* held = builtin_namespace_value(m);
			if (!held || held->is_function()) { return refusal(lib_, "an untrusted template sees only args: '::" + std::string(m->member) + "' is not available"); }
			return script_value(held->deref());
		}
		auto object = eval(m->object.get());
		if (!object) { return object; }
		script_value v = object.value().deref();
		if (m->null_safe && v.is_null()) { return null_value(); }
		const std::string_view name = m->member;
		if (v.raw_storage_index() == script_value::TYPEID_MAP) {
			const auto& map = v.as_map();
			auto found = map.find(script_value(std::string(name), eng_));
			return refusal(lib_, map_member_text(name));
		}
		if (v.is_math()) {
			const int i = math::component_of(math::kind_of(v), name);
			if (i >= 0) { return math::component_value(v, static_cast<size_t>(i), eng_); }
			return refusal(lib_, std::string(math_type_name(v.type())) + " has no member '" + std::string(name) + "'");
		}
		if (v.raw_storage_index() == script_value::TYPEID_OBJECT) {
			auto instance = v.get_class_instance();
			const uint64_t id = m->member_id != UINT64_MAX ? m->member_id : symbols().intern(name);
			if (instance && !instance->has_cpp_object() && !v.is_shared_ptr_type()) {
				const class_definition* def = instance->get_class_definition();
				if (def && def->is_script_class() && !def->user_accessor(symbols().intern("_get_" + std::string(name)))) {
					if (const script_value* field = instance->find_field_value(id)) { return script_value(field->deref()); }
				}
			}
			return refusal(lib_, "an untrusted template reads the plain fields of a script class instance: '" + std::string(name) + "' is not one");
		}
		return refusal(lib_, std::string(kind_name(v)) + " has no member '" + std::string(name) + "'");
	}

	// A splice counts the bytes it writes and a body its own text, so a nested template's text counts each time it is spliced:
	// the limit bounds the work a render does
	R untrusted_render::join(const call_expr* c) {
		std::string out;
		for (const auto& part : c->arguments) {
			auto v = eval(part.get());
			if (!v) { return v; }
			const script_value& text = v.value().deref();
			if (text.raw_storage_index() != script_value::TYPEID_STRING) { return refusal(lib_, "a template part is not text"); }
			if (part->get_type() == node_type::literal_expr && !counts(text.unchecked_as_string().size())) { return output_limit(); }
			out += text.unchecked_as_string();
		}
		return lib_.make_html(std::move(out));
	}

	JAI_NOINLINE R untrusted_render::step_limit() const {
		return refusal(lib_, "an untrusted template ran past its " + std::to_string(step_limit_) + "-step limit: the host raises it with engine::untrusted_template_step_limit");
	}

	// A code template's statements (rule_walk::walk_code admitted them): its text runs write code_out_, its last statement returns it
	R untrusted_render::run_code(const block_stmt& a_body) {
		std::optional<script_value> result;
		code_out_.clear();
		if (auto ran = exec_block(a_body, result); !ran) { return ran.error_value(); }
		if (!result) { return lib_.make_html(std::move(code_out_)); }
		return std::move(*result);
	}

	checked_result<void> untrusted_render::exec_block(const block_stmt& a_block, std::optional<script_value>& a_result) {
		const size_t mark = names_.size();
		auto unwind = [&] { while (names_.size() > mark) { names_.pop_back(); } };
		for (const auto& d : a_block.declarations) {
			if (a_result) { break; }
			if (!d) { continue; }
			if (d->get_type() == node_type::variable_decl) {
				const auto& v = static_cast<const variable_decl&>(*d);
				if (v.name_id == ids_.buffer) { continue; }
				script_value value = null_value();
				if (v.initializer) {
					auto evaluated = eval(v.initializer.get());
					if (!evaluated) { unwind(); return evaluated.error_value(); }
					value = evaluated.value().deref();
				}
				names_.push_back({v.name_id, std::move(value)});
				continue;
			}
			if (d->get_type() != node_type::statement_decl) { unwind(); return refusal(lib_, "an untrusted template's code is declarations, if, else and for over a value").error_value(); }
			if (auto ran = exec_statement(static_cast<const statement_decl&>(*d).statement.get(), a_result); !ran) { unwind(); return ran; }
		}
		unwind();
		return {};
	}

	checked_result<void> untrusted_render::exec_statement(const statement* s, std::optional<script_value>& a_result) {
		if (!s) { return {}; }
		stack_.guard(s->location);
		if (auto spent = budget(); !spent) { return spent; }
		if (const call_expr* run = text_run(ids_, s)) {
			for (size_t i = 1; i < run->arguments.size(); ++i) {
				auto part = eval(run->arguments[i].get());
				if (!part) { return part.error_value(); }
				const script_value& text = part.value().deref();
				if (text.raw_storage_index() != script_value::TYPEID_STRING) { return refusal(lib_, "a template part is not text").error_value(); }
				const std::string& bytes = text.unchecked_as_string();
				if (run->arguments[i]->get_type() == node_type::literal_expr && !counts(bytes.size())) { return output_limit().error_value(); }
				if (!limits_.memory_admits(bytes.size())) [[unlikely]] { return raise_memory_cap(limits_); }
				code_out_ += bytes;
			}
			return {};
		}
		switch (s->get_type()) {
			case node_type::block_stmt:
				return exec_block(static_cast<const block_stmt&>(*s), a_result);
			case node_type::if_stmt: {
				const auto* i = static_cast<const if_stmt*>(s);
				auto condition = eval(i->condition.get());
				if (!condition) { return condition.error_value(); }
				if (object_like(condition.value().deref())) { return refuse_object("test").error_value(); }
				return exec_statement(template_truthy_of(condition.value()) ? i->then_statement.get() : i->else_statement.get(), a_result);
			}
			case node_type::range_for_stmt: {
				const auto* r = static_cast<const range_for_stmt*>(s);
				auto container = eval(r->container.get());
				if (!container) { return container.error_value(); }
				const script_value values = container.value().deref();
				if (values.raw_storage_index() != script_value::TYPEID_ARRAY) {
					if (object_like(values)) { return refuse_object("iterate").error_value(); }
					return refusal(lib_, "an untrusted template's for iterates an array").error_value();
				}
				for (const script_value& element : values.unchecked_array_node()->materialize_values(eng_)) {
					if (auto spent = budget(); !spent) { return spent; }
					names_.push_back({r->variable_name_id, element.deref()});
					auto ran = exec_statement(r->body.get(), a_result);
					names_.pop_back();
					if (!ran) { return ran; }
					if (a_result) { break; }
				}
				return {};
			}
			case node_type::return_stmt:
				a_result = lib_.make_html(std::move(code_out_));
				return {};
			default:
				return refusal(lib_, "an untrusted template's code is declarations, if, else and for over a value").error_value();
		}
	}

	JAI_NOINLINE R untrusted_render::output_limit() const {
		return refusal(lib_, "an untrusted template's output passed its " + std::to_string(limit_) + "-byte limit: the host raises it with engine::untrusted_template_output_limit");
	}

	JAI_NOINLINE R trusted_output_limit(const library& a_lib, size_t a_limit) {
		return refusal(a_lib, "template()'s output passed its " + std::to_string(a_limit) + "-byte limit: the host raises it with engine::template_output_limit");
	}

	// ------------------------------------------------------------------ web::attr and web::classes

	std::string lowered(std::string_view a_text) {
		std::string result(a_text);
		for (char& c : result) { if (c >= 'A' && c <= 'Z') { c = static_cast<char>(c - 'A' + 'a'); } }
		return result;
	}

	bool attribute_name(std::string_view a_name) {
		if (a_name.empty() || !std::isalpha(static_cast<unsigned char>(a_name[0]))) { return false; }
		return std::all_of(a_name.begin() + 1, a_name.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == ':'; });
	}

	// The attributes a browser follows as a URL
	bool url_attribute(std::string_view a_lower) {
		static constexpr std::string_view k_urls[] = {"href", "src", "action", "formaction", "xlink:href", "poster", "cite", "background", "codebase",
			"data", "manifest", "ping", "longdesc", "usemap", "srcset", "lowsrc", "dynsrc", "profile"};
		return std::find(std::begin(k_urls), std::end(k_urls), a_lower) != std::end(k_urls);
	}

	// A URL's scheme as a browser reads it, past leading blanks and controls and the tabs and line breaks it drops, lowercased; empty
	// when no ':' ends one (a relative path such as "javascript")
	std::string url_scheme(std::string_view a_url, std::string_view* a_rest = nullptr) {
		std::string scheme;
		for (size_t i = 0; i < a_url.size(); ++i) {
			const char c = a_url[i];
			if (static_cast<unsigned char>(c) <= 0x20 && scheme.empty()) { continue; }
			if (c == '\t' || c == '\n' || c == '\r') { continue; }
			if (c == ':') {
				if (a_rest) { *a_rest = a_url.substr(i + 1); }
				return scheme;
			}
			if (scheme.size() > 16 || c == '/' || c == '?' || c == '#') { return {}; }
			scheme += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
		}
		return {};
	}

	// What a URL attribute refuses in one URL: a script scheme anywhere, a data: URL but an image other than SVG in src or srcset
	std::string refused_url(std::string_view a_url, std::string_view a_lower, std::string_view a_name) {
		std::string_view rest;
		const std::string scheme = url_scheme(a_url, &rest);
		if (scheme == "javascript" || scheme == "vbscript") {
			return "web::attr refuses a " + scheme + ": URL in '" + std::string(a_name) + "': the browser runs it as script";
		}
		if (scheme == "data") {
			std::string media;   // the type as a browser reads it: tabs and line breaks dropped, the spaces around it trimmed
			for (char c : rest.substr(0, rest.find_first_of(";,"))) {
				if (c != '\t' && c != '\n' && c != '\r') { media += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); }
			}
			const size_t first = media.find_first_not_of(" \f");
			media = first == std::string::npos ? std::string() : media.substr(first, media.find_last_not_of(" \f") - first + 1);
			const bool image = media.compare(0, 6, "image/") == 0 && media != "image/svg+xml";
			if (!image || (a_lower != "src" && a_lower != "srcset")) {
				return "web::attr refuses a data: URL in '" + std::string(a_name) + "': only an image other than SVG, in src or srcset";
			}
		}
		return {};
	}

	// srcset's candidates: each a URL up to a blank (its trailing commas dropped), then descriptors up to a ','
	std::string refused_srcset(std::string_view a_value, std::string_view a_name) {
		size_t i = 0;
		while (i < a_value.size()) {
			while (i < a_value.size() && (a_value[i] == ',' || std::isspace(static_cast<unsigned char>(a_value[i])))) { ++i; }
			size_t end = i;
			while (end < a_value.size() && !std::isspace(static_cast<unsigned char>(a_value[end]))) { ++end; }
			std::string_view url = a_value.substr(i, end - i);
			const bool ends_candidate = !url.empty() && url.back() == ',';
			while (!url.empty() && url.back() == ',') { url.remove_suffix(1); }
			if (!url.empty()) {
				if (std::string refused = refused_url(url, "srcset", a_name); !refused.empty()) { return refused; }
			}
			i = end;
			if (!ends_candidate) { while (i < a_value.size() && a_value[i] != ',') { ++i; } }
		}
		return {};
	}

	JAI_NOINLINE R attr_refused(const library& a_lib, std::string a_text) { return refusal(a_lib, a_text); }

	checked_result<void> append_classes(const library& a_lib, const script_value& a_value, std::string& a_out) {
		const script_value& v = a_value.deref();
		auto word = [&](std::string_view a_word) {
			const size_t start = a_word.find_first_not_of(" \t\r\n");
			if (start == std::string_view::npos) { return; }
			const size_t end = a_word.find_last_not_of(" \t\r\n");
			if (!a_out.empty()) { a_out += ' '; }
			a_out.append(a_word.substr(start, end - start + 1));
		};
		if (v.is_text()) { word(v.unchecked_text()); return {}; }
		if (v.raw_storage_index() == script_value::TYPEID_ARRAY) {
			for (const script_value& element : v.unchecked_array_node()->materialize_values(a_lib.eng)) {
				const script_value& e = element.deref();
				if (!e.is_text()) { return attr_refused(a_lib, "web::classes takes text, arrays of text and maps of class names to bools").error_value(); }
				word(e.unchecked_text());
			}
			return {};
		}
		if (v.raw_storage_index() == script_value::TYPEID_MAP) {
			for (const auto& [key, on] : v.as_map()) {
				if (!key.deref().is_text() || on.deref().raw_storage_index() != script_value::TYPEID_BOOL) {
					return attr_refused(a_lib, "web::classes takes text, arrays of text and maps of class names to bools").error_value();
				}
				if (on.deref().unchecked_as_bool()) { word(key.deref().unchecked_text()); }
			}
			return {};
		}
		return attr_refused(a_lib, "web::classes takes text, arrays of text and maps of class names to bools").error_value();
	}

	// web::attr(name, value): ` name="value"` escaped, ` name` for true, nothing for false or null, a class list joined. It refuses
	// what escaping cannot protect: an event handler, a style, a srcdoc and a script URL
	R attr_html(const library& a_lib, const std::vector<script_value>& a_args, bool a_untrusted = false) {
		if (a_args.size() != 2) { return R(make_error_code(runtime_error_code::argument_count_mismatch), "web::attr takes 2 arguments (name, value)"); }
		const script_value& name_value = a_args[0].deref();
		if (!name_value.is_text() || !attribute_name(name_value.unchecked_text())) {
			return attr_refused(a_lib, "web::attr: '" + (name_value.is_text() ? name_value.unchecked_text() : std::string("?")) + "' is not an attribute name");
		}
		const std::string name = name_value.unchecked_text();
		const std::string lower = lowered(name);
		if (lower.size() > 2 && lower.compare(0, 2, "on") == 0) {
			return attr_refused(a_lib, "web::attr refuses event attribute '" + name + "': the browser runs its value as script, which escaping does not protect; write it in the template's text");
		}
		if (lower == "style" || lower == "srcdoc") {
			return attr_refused(a_lib, "web::attr refuses '" + name + "': its value is " + (lower == "style" ? "CSS" : "a whole HTML document") +
				", which escaping does not protect; write it in the template's text");
		}
		const script_value& v = a_args[1].deref();
		if (v.is_null() || (v.raw_storage_index() == script_value::TYPEID_BOOL && !v.unchecked_as_bool())) { return a_lib.make_html("", a_untrusted); }
		if (v.raw_storage_index() == script_value::TYPEID_BOOL) { return a_lib.make_html(" " + name, a_untrusted); }
		std::string text;
		if (lower == "class" && (v.raw_storage_index() == script_value::TYPEID_ARRAY || v.raw_storage_index() == script_value::TYPEID_MAP)) {
			if (auto joined = append_classes(a_lib, v, text); !joined) { return joined.error_value(); }
			if (text.empty()) { return a_lib.make_html("", a_untrusted); }
		} else {
			auto plain = trusted_text(a_lib, v, nullptr);
			if (!plain) { return plain.error_value(); }
			text = std::move(plain.value());
		}
		if (url_attribute(lower)) {
			if (std::string refused = lower == "srcset" ? refused_srcset(text, name) : refused_url(text, lower, name); !refused.empty()) {
				return attr_refused(a_lib, std::move(refused));
			}
		}
		std::string out = " " + name + "=\"";
		stdlib::web_text_detail::append_html_escaped(text, out);
		out += '"';
		if (const size_t limit = a_untrusted ? 0 : engine_access::execution_limits(*a_lib.eng).template_output_limit; limit != 0 && out.size() > limit) {
			return trusted_output_limit(a_lib, limit);   // an untrusted render answers to its own limit (untrusted_render::namespace_call)
		}
		if (!builtin_memory_admits(a_lib.eng, out.size())) [[unlikely]] { return builtin_memory_cap(a_lib.eng); }
		return a_lib.make_html(std::move(out), a_untrusted);
	}

	R untrusted_render::splice(const call_expr* c) {
		auto v = eval(c->arguments[0].get());
		if (!v) { return v; }
		std::string spec_text, description;
		const std::string* spec = nullptr;
		if (c->arguments.size() > 1 && c->arguments[1]->get_type() == node_type::literal_expr) {
			spec_text = static_cast<const literal_expr*>(c->arguments[1].get())->value.unchecked_as_string();
			if (!spec_text.empty()) { spec = &spec_text; }
		}
		if (c->arguments.size() > 2 && c->arguments[2]->get_type() == node_type::literal_expr) {
			description = static_cast<const literal_expr*>(c->arguments[2].get())->value.unchecked_as_string();
		}
		std::string out;
		auto appended = append_splice(lib_, v.value(), spec, true, out, description, [this](const script_value& a_value, const std::string* a_spec) { return plain_text(a_value, a_spec); });
		if (!appended) { return appended.error_value(); }
		if (!counts(out.size())) { return output_limit(); }
		if (!limits_.memory_admits(out.size())) [[unlikely]] { return raise_memory_cap(limits_); }
		return script_value(std::move(out), eng_);
	}

	R untrusted_render::eval_call(const call_expr* c) {
		const expression* callee = c->callee.get();
		if (callee->get_type() == node_type::identifier_expr) {
			const uint64_t id = static_cast<const identifier_expr*>(callee)->symbol_id;
			if (id == ids_.joiner) {
				auto result = join(c);
				return result;
			}
			if (id == ids_.splice) { return splice(c); }
			if ((id == ids_.format_value || id == ids_.splice_formatter) && c->arguments.size() == 2) {
				auto v = eval(c->arguments[0].get());
				if (!v) { return v; }
				auto s = eval(c->arguments[1].get());
				if (!s) { return s; }
				if (!s.value().deref().is_string()) { return refusal(lib_, "format_value expects (value, spec_string)"); }
				const std::string spec = s.value().deref().as_string();
				auto text = plain_text(v.value().deref(), &spec);
				if (!text) { return text.error_value(); }
				return script_value(std::move(text.value()), eng_);
			}
			return refusal(lib_, "an untrusted template calls only built-in methods and the string::, array::, map::, web::attr and web::classes functions");
		}
		if (callee->get_type() == node_type::member_expr && static_cast<const member_expr*>(callee)->is_static) {
			return namespace_call(c, static_cast<const member_expr*>(callee));
		}
		if (callee->get_type() != node_type::member_expr) {
			return refusal(lib_, "an untrusted template does not call function values");
		}
		const auto* m = static_cast<const member_expr*>(callee);
		auto receiver = eval(m->object.get());
		if (!receiver) { return receiver; }
		std::vector<script_value> args;
		args.reserve(c->arguments.size());
		for (const auto& a : c->arguments) {
			auto v = eval(a.get());
			if (!v) { return v; }
			args.push_back(v.value().deref());
		}
		if (m->null_safe && receiver.value().deref().is_null()) { return null_value(); }
		return method(receiver.value().deref(), m, std::move(args));
	}

	// The engine's own function or value in string::, array:: or map::; null for anything else, a script's own function there included
	const script_value* untrusted_render::builtin_namespace_value(const member_expr* a_member) const {
		if (!ids_.builtin_namespace(a_member)) { return nullptr; }
		const auto* base = static_cast<const identifier_expr*>(a_member->object.get());
		auto& spaces = engine_access::script_namespaces(*eng_);
		auto space = spaces.find(base->symbol_id);
		if (space == spaces.end() || !space->second) { return nullptr; }
		const uint64_t id = a_member->member_id != UINT64_MAX ? a_member->member_id : symbols().intern(a_member->member);
		auto held = space->second->variables.find(id);
		if (held == space->second->variables.end()) { return nullptr; }
		const script_value& v = held->second;
		if (v.is_function()) {
			const script_function& fn = v.unchecked_as_function();
			if (fn.target<script_callable_thunk>() || fn.target<script_method_dispatch>() || fn.target<script_static_method_dispatch>() || fn.target<bound_method_fn>()) { return nullptr; }
		}
		return &v;
	}

	R untrusted_render::namespace_call(const call_expr* c, const member_expr* a_callee) {
		const script_value* held = builtin_namespace_value(a_callee);
		if (!held || !held->is_function()) {
			return refusal(lib_, "an untrusted template calls only built-in methods and the string::, array::, map::, web::attr and web::classes functions: '" + std::string(a_callee->member) + "(...)' is not allowed");
		}
		const script_value fn = *held;
		std::vector<script_value> args;
		args.reserve(c->arguments.size());
		for (const auto& a : c->arguments) {
			auto v = eval(a.get());
			if (!v) { return v; }
			args.push_back(v.value().deref());
		}
		for (const auto& a : args) {
			if (object_like(a) || (data_has_objects_ && holds_object(a))) { return refuse_object("pass a built-in function"); }
		}
		if (a_callee->member == "attr" && static_cast<const identifier_expr*>(a_callee->object.get())->symbol_id == ids_.web_ns) {
			R made = attr_html(lib_, args, true);
			if (made && limit_ != 0) {
				if (const html_text* h = lib_.as_html(made.value()); h && h->text.size() > limit_) { return output_limit(); }
			}
			return made;
		}
		R result = fn.unchecked_as_function()(args);
		if (result && limit_ != 0) {
			const script_value& made = result.value().deref();
			if (made.raw_storage_index() == script_value::TYPEID_STRING && made.unchecked_as_string().size() > limit_) { return output_limit(); }
		}
		return result;
	}

	checked_result<bool> sandbox_equal(void*, const script_value& a, const script_value& b) {
		return a.deref() == b.deref();
	}
	bool sandbox_unwinding(void*) { return false; }

	R untrusted_render::method(const script_value& a_receiver, const member_expr* a_callee, std::vector<script_value> a_args) {
		const std::string_view name = a_callee->member;
		const uint64_t id = a_callee->member_id != UINT64_MAX ? a_callee->member_id : symbols().intern(name);
		if (object_like(a_receiver)) { return refuse_object("call a method of"); }
		if (data_has_objects_) {
			if (holds_object(a_receiver)) { return refuse_object("call a built-in method over"); }
			for (const auto& a : a_args) { if (holds_object(a)) { return refuse_object("pass a built-in method"); } }
		}
		if (a_receiver.is_math()) {
			const math_fn fn = vec_method_fn(a_receiver.type(), name);
			if (fn == math_fn::none) { return refusal(lib_, std::string(math_type_name(a_receiver.type())) + " has no member '" + std::string(name) + "'"); }
			return call_vec_method(fn, a_receiver, a_args, eng_);
		}
		if (!lib_.methods) {
			lib_.methods = std::make_unique<builtin_method_registries>();
			init_builtin_method_registries(&symbols(), *lib_.methods);
		}
		// a template uses every value it computes, and an in-place builtin returns nothing: the language's error, with its copy twin
		if (auto twin = in_place_builtin(lib_.methods->in_place, a_receiver, id)) { return in_place_result_error(&symbols(), a_callee, *twin); }
		const std::unordered_map<uint64_t, builtin_method>* table = nullptr;
		switch (a_receiver.raw_storage_index()) {
			case script_value::TYPEID_STRING: table = &lib_.methods->string_methods; break;
			case script_value::TYPEID_UTF8_STRING: table = &lib_.methods->utf8_methods; break;
			case script_value::TYPEID_ARRAY: table = &lib_.methods->array_methods; break;
			case script_value::TYPEID_MAP: table = &lib_.methods->map_methods; break;
			default: break;
		}
		auto found = table ? table->find(id) : decltype(table->end()){};
		if (!table || found == table->end()) {
			if (a_receiver.raw_storage_index() == script_value::TYPEID_MAP) { return refusal(lib_, map_member_text(name)); }
			return refusal(lib_, std::string(kind_name(a_receiver)) + " has no member '" + std::string(name) + "'");
		}
		builtin_method_context ctx;
		ctx.engine_ref = eng_;
		ctx.symbolizer = &symbols();
		ctx.equal_fn = &sandbox_equal;
		ctx.unwinding_fn = &sandbox_unwinding;
		ctx.backend_self = this;
		script_value self = a_receiver;
		R result = found->second(ctx, self, a_args);
		if (result && limit_ != 0) {
			const script_value& made = result.value().deref();
			if (made.raw_storage_index() == script_value::TYPEID_STRING && made.unchecked_as_string().size() > limit_) { return output_limit(); }
		}
		return result;
	}

	std::shared_ptr<const untrusted_program> compile_scoped(library& a_lib, const std::string& a_content, const std::string& a_label, std::string& a_error) {
		const std::string key = a_label + '\n' + a_content;
		if (auto it = a_lib.untrusted_programs.find(key); it != a_lib.untrusted_programs.end()) { return it->second; }
		load_phase_scope reporting(engine_access::load_report_collector(*a_lib.eng), a_label, load_phase::template_compile);
		string_symbolizer* symbols = engine_access::get_symbolizer(*a_lib.eng);
		auto program = std::make_shared<untrusted_program>();
		const bool code = lexer::template_has_code_lines(a_content);
		lexer lex(a_content, symbols, a_label);
		const std::vector<token> tokens = code ? std::vector<token>{token(token_type::eof, std::string_view(), source_location{a_label, 1, 1})}
		                                       : lex.tokenize_template(a_lib.joiner, a_lib.splice);
		static const std::unordered_set<std::string> no_template_types;
		parser prs(tokens, symbols, a_lib.eng, no_template_types, a_label);
		prs.source_text(a_content);
		auto body = code ? prs.parse_untrusted_template_code(a_content, a_label) : prs.parse_untrusted_template_body();
		if (!body) {
			a_error = format_error(body, *symbols);
			return nullptr;
		}
		program->body = std::move(body.value());
		if (a_lib.untrusted_programs.size() >= 256) { a_lib.untrusted_programs.clear(); }
		a_lib.untrusted_programs.emplace(key, program);
		return program;
	}

	R render_scoped(library& a_lib, const std::shared_ptr<const untrusted_program>& a_program, const script_value& a_data) {
		const script_value& data = a_data.deref();
		if (data.raw_storage_index() != script_value::TYPEID_MAP) { return a_lib.refused("untrusted_template's second argument is a map"); }
		untrusted_render render(a_lib, a_program);
		R result = render.render(data.clone());
		return result;
	}

} // namespace

void untrusted_violations(const expression& body, string_symbolizer& symbols, std::vector<violation>& out) {
	rule_walk walk(symbols, out);
	try {
		walk.walk(&body);
	} catch (const nesting_exhausted& e) {
		out.push_back({e.location(), std::string(k_nesting_too_deep_listing)});
	}
}

untrusted_file resolve_untrusted_file(engine& eng, const std::string& path, const std::string& from) {
	namespace fs = std::filesystem;
	untrusted_file result;
	const fs::path asked = fs::path(path);
	// a drive prefix refuses on every platform, where only Windows' fs::path gives it a root name
	const bool names_a_drive = path.size() >= 2 && path[1] == ':' && std::isalpha(static_cast<unsigned char>(path[0]));
	if (path.empty() || path.front() == '/' || path.front() == '\\' || names_a_drive || asked.has_root_name() || asked.has_root_directory()) {
		result.error = "untrusted_template: '" + path + "' is not a path relative to its template directories";
		return result;
	}
	size_t start = 0;
	while (start <= path.size()) {
		const size_t end = path.find_first_of("/\\", start);
		const std::string segment = path.substr(start, end == std::string::npos ? std::string::npos : end - start);
		if (segment == "..") {
			result.error = "untrusted_template: '" + path + "' names a parent directory (..)";
			return result;
		}
		if (end == std::string::npos) { break; }
		start = end + 1;
	}
	std::error_code ec;
	bool escaped = false;
	for (const std::string& listed : eng.untrusted_template_dirs()) {
		auto located = resolve_on_import_ladder(listed, &eng, from);   // a relative folder resolves as an import's file does
		if (!located) { continue; }
		const fs::path folder = fs::weakly_canonical(fs::path(located.value()), ec);
		if (ec || !fs::is_directory(folder, ec)) { ec.clear(); continue; }
		const fs::path candidate = fs::weakly_canonical(folder / asked, ec);
		if (ec || !fs::is_regular_file(candidate, ec)) { ec.clear(); continue; }
		if (!lies_inside(candidate, folder)) { escaped = true; continue; }
		result.resolved = candidate.string();
		return result;
	}
	result.error = escaped ? "untrusted_template: '" + path + "' leaves its template directory through a link"
	                       : "template file '" + path + "' not found in the untrusted template directories";
	return result;
}

void register_library(engine& eng) {
	engine_access::library_names own_names(eng);
	dynamic_binder<html_text>(eng, "web::html")
		.constructor<>()
		.method("to_string", &html_text::to_string)
		.clone_by_copy()
		.build();
	engine_access::library_class(eng, "web::html");
	const auto html_class = engine_access::get_class_definition(eng, "web::html");
	auto lib = std::make_shared<library>();
	lib->eng = &eng;
	lib->html_class = html_class.get();
	lib->html_type = html_class->get_type_id();
	lib->joiner = engine_access::symbolize(eng, k_joiner);
	lib->splice = engine_access::symbolize(eng, k_splice);
	lib->raw = engine_access::symbolize(eng, k_raw);
	lib->format_value = engine_access::symbolize(eng, "format_value");
	lib->args = engine_access::symbolize(eng, "args");

	const uint64_t reflect_id = engine_access::symbolize(eng, "reflect");
	auto& reflect_space = engine_access::script_namespaces(eng)[reflect_id];
	if (!reflect_space) { reflect_space = std::make_shared<script_namespace_data>(); }
	engine_access::set_namespace_entry(eng, reflect_id, engine_access::symbolize(eng, "untrusted_template_dirs"), script_value::make_function([lib](const std::vector<script_value>& a_args) -> R {
		if (!a_args.empty()) { return R(make_error_code(runtime_error_code::argument_count_mismatch), "reflect::untrusted_template_dirs takes no arguments"); }
		script_value dirs = script_value::make_array(engine_access::get_type_info_string(*lib->eng), lib->eng);
		for (const auto& dir : lib->eng->untrusted_template_dirs()) { dirs.unchecked_get_array_storage()->push(script_value(dir, lib->eng)); }
		return dirs;
	}, &eng));

	eng.add_variadic_function(std::string(k_joiner), [lib](const std::vector<script_value>& a_args) -> R {
		size_t total = 0;
		for (const auto& part : a_args) {
			const script_value& text = part.deref();
			if (text.raw_storage_index() != script_value::TYPEID_STRING) { return lib->refused("a template part is not text"); }
			total += text.unchecked_as_string().size();
		}
		if (const size_t limit = engine_access::execution_limits(*lib->eng).template_output_limit; limit != 0 && total > limit) { return trusted_output_limit(*lib, limit); }
		if (!builtin_memory_admits(lib->eng, total)) [[unlikely]] { return builtin_memory_cap(lib->eng); }
		std::string out;
		out.reserve(total);
		for (const auto& part : a_args) { out += part.deref().unchecked_as_string(); }
		return lib->make_html(std::move(out));
	}, serial);

	eng.add_variadic_function(std::string(k_splice), [lib](const std::vector<script_value>& a_args) -> R {
		if (a_args.size() != 3 || !a_args[1].deref().is_string() || !a_args[2].deref().is_string()) { return lib->refused("a template splice takes a value, a format spec and its spelling"); }
		const std::string spec_text = a_args[1].deref().as_string();
		const std::string* spec = spec_text.empty() ? nullptr : &spec_text;
		std::string out;
		auto appended = append_splice(*lib, a_args[0], spec, false, out, a_args[2].deref().as_string(),
			[&lib](const script_value& a_value, const std::string* a_spec) { return trusted_text(*lib, a_value, a_spec); });
		if (!appended) { return appended.error_value(); }
		if (engine_access::backend_unwinding(*lib->eng)) { return script_value(std::monostate{}, lib->eng); }
		if (const size_t limit = engine_access::execution_limits(*lib->eng).template_output_limit; limit != 0 && out.size() > limit) { return trusted_output_limit(*lib, limit); }
		if (!builtin_memory_admits(lib->eng, out.size())) [[unlikely]] { return builtin_memory_cap(lib->eng); }
		return script_value(std::move(out), lib->eng);
	}, serial);

	eng.add_variadic_function(std::string(k_text), [lib](const std::vector<script_value>& a_args) -> R {
		if (a_args.empty() || a_args[0].deref().raw_storage_index() != script_value::TYPEID_STRING) { return lib->refused("a template part is not text"); }
		const size_t written = a_args[0].deref().unchecked_as_string().size();
		size_t total = written;
		for (size_t i = 1; i < a_args.size(); ++i) {
			const script_value& text = a_args[i].deref();
			if (text.raw_storage_index() != script_value::TYPEID_STRING) { return lib->refused("a template part is not text"); }
			total += text.unchecked_as_string().size();
		}
		if (const size_t limit = engine_access::execution_limits(*lib->eng).template_output_limit; limit != 0 && total > limit) { return trusted_output_limit(*lib, limit); }
		if (!builtin_memory_admits(lib->eng, total - written)) [[unlikely]] { return builtin_memory_cap(lib->eng); }
		std::string out;
		out.reserve(total - written);
		for (size_t i = 1; i < a_args.size(); ++i) { out += a_args[i].deref().unchecked_as_string(); }
		return script_value(std::move(out), lib->eng);
	}, serial);

	const uint64_t web_id = engine_access::symbolize(eng, "web");
	auto& web_space = engine_access::script_namespaces(eng)[web_id];
	if (!web_space) { web_space = std::make_shared<script_namespace_data>(); }
	const uint64_t attr_id = engine_access::symbolize(eng, "attr");
	engine_access::set_namespace_entry(eng, web_id, attr_id, script_value::make_function([lib](const std::vector<script_value>& a_args) -> R {
		return attr_html(*lib, a_args);
	}, &eng));
	host_entry_signature attr_signature;
	attr_signature.min_args = 2;
	attr_signature.max_args = 2;
	attr_signature.params = {script_value_type::jai_string_type, script_value_type::jai_any_type};
	attr_signature.result = script_value_type::jai_object_type;
	attr_signature.result_class = "web::html";
	web_space->signatures[attr_id] = std::move(attr_signature);
	engine_access::serial_function(eng, "web::attr");   // a value's text may run its class's to_string, as a splice's does
	const uint64_t classes_id = engine_access::symbolize(eng, "classes");
	engine_access::set_namespace_entry(eng, web_id, classes_id, script_value::make_function([lib](const std::vector<script_value>& a_args) -> R {
		std::string joined;
		for (const auto& value : a_args) {
			if (auto appended = append_classes(*lib, value, joined); !appended) { return appended.error_value(); }
		}
		if (!builtin_memory_admits(lib->eng, joined.size())) [[unlikely]] { return builtin_memory_cap(lib->eng); }
		return script_value(std::move(joined), lib->eng);
	}, &eng));
	host_entry_signature classes_signature;
	classes_signature.min_args = 0;
	classes_signature.max_args = 64;
	classes_signature.result = script_value_type::jai_string_type;
	web_space->signatures[classes_id] = std::move(classes_signature);

	eng.add_variadic_function(std::string(k_raw), [lib](const std::vector<script_value>& a_args) -> R {
		if (a_args.size() != 1) { return R(make_error_code(runtime_error_code::argument_count_mismatch), "raw() takes 1 argument"); }
		if (const html_text* h = lib->as_html(a_args[0])) { return lib->make_html(h->text); }
		auto text = lib->eng->text_of(a_args[0]);
		if (!text) { return text.error_value(); }
		return lib->make_html(std::move(text.value()));
	}, serial);

	eng.add_variadic_function(std::string(k_untrusted), [lib](const std::vector<script_value>& a_args) -> R {
		if (a_args.size() != 3 || !a_args[0].deref().is_string() || !a_args[1].deref().is_string()) { return lib->refused("untrusted_template_text(text, map) takes a text and a map"); }
		if (auto allowed = lib->eng->require_permission(permissions::untrusted_template); !allowed) { return allowed.error_value(); }
		std::string error;
		auto program = compile_scoped(*lib, a_args[0].deref().as_string(), a_args[1].deref().as_string(), error);
		if (!program) { return lib->refused(error); }
		return render_scoped(*lib, program, a_args[2]);
	}, serial);

	eng.add_variadic_function(std::string(k_untrusted_file), [lib](const std::vector<script_value>& a_args) -> R {
		if (a_args.size() != 3 || !a_args[0].deref().is_string() || !a_args[1].deref().is_string()) { return lib->refused("untrusted_template(path, map) takes a path and a map"); }
		engine& e = *lib->eng;
		if (auto allowed = e.require_permission(permissions::untrusted_template); !allowed) { return allowed.error_value(); }
		const untrusted_file found = resolve_untrusted_file(e, a_args[0].deref().as_string(), a_args[1].deref().as_string());
		if (!found.error.empty()) { return lib->refused(found.error); }
		const std::string& resolved_path = found.resolved;
		untrusted_file_entry& file = lib->untrusted_files[resolved_path];
		if (!file.loaded || check_due(e, file.next_check)) {
			uint64_t mtime = 0, size = 0;
			const bool stamped = engine_access::stamp_source(e, resolved_path, mtime, size);
			const bool moved = !file.loaded || !stamped || mtime != file.mtime || size != file.size;
			const bool held = file.loaded && file.failed && stamped && mtime == file.failed_mtime && size == file.failed_size;
			if (moved && !held) {
				// the text and the stamp remembered for it (the version kept, or the failure held) come from one load; a file
				// that never read whole keeps the version rendered before, and is the first render's error
				loaded_source source = engine_access::load_source(e, resolved_path, source_mode::binary);
				if (source.status != loaded_source::state::loaded) {
					if (!file.loaded) {
						return lib->refused(source.status == loaded_source::state::unsettled ? unsettled_source_text(resolved_path)
							: "template file '" + a_args[0].deref().as_string() + "' cannot be read");
					}
				} else {
					std::string error;
					if (!compile_scoped(*lib, source.text, resolved_path, error)) {
						if (!file.loaded) { return lib->refused(error); }
						file.failed = source.stamp.stamped;
						file.failed_mtime = source.stamp.mtime;
						file.failed_size = source.stamp.size;
						return lib->refused(error);
					}
					file.content = std::move(source.text);
					file.loaded = true;
					file.failed = false;
					file.mtime = source.stamp.mtime;
					file.size = source.stamp.size;
				}
			}
		}
		std::string error;
		auto program = compile_scoped(*lib, file.content, resolved_path, error);
		if (!program) { return lib->refused(error); }
		return render_scoped(*lib, program, a_args[2]);
	}, serial);

	// template(path, a, b, ...) with a path known at run time: the unit `(auto& a, auto& b) => template("<file>", a, b);` renders
	// the file with its literal path, so it expands, checks and reloads as a literal path does; the function it made renders
	// until the file (or a template it reads) changes and checks again
	eng.add_variadic_function(std::string(k_dynamic), [lib](const std::vector<script_value>& a_args) -> R {
		if (a_args.size() != 3 || !a_args[1].deref().is_string() || !a_args[2].deref().is_string()) { return lib->refused("template() takes a path, then the names the template sees"); }
		engine& e = *lib->eng;
		if (!a_args[0].deref().is_string()) { return R(make_error_code(runtime_error_code::type_mismatch), "{0}", engine_access::park_error_text(e, "template() path is not a string")); }
		const std::string path = a_args[0].deref().as_string();
		if (auto allowed = e.require_permission(permissions::filesystem); !allowed) { return allowed.error_value(); }
		auto resolved = resolve_include_path(path, &e, a_args[2].deref().as_string());
		if (!resolved) { return lib->refused("template file '" + path + "' not found"); }
		const std::string names = a_args[1].deref().as_string();
		dynamic_entry& entry = lib->dynamic_templates[resolved.value() + '\n' + names];
		if (entry.function && !check_due(e, entry.next_check)) { return *entry.function; }
		if (entry.unit.empty()) {
			std::string params, passed;
			size_t start = 0;
			while (start <= names.size() && !names.empty()) {
				size_t end = names.find(',', start);
				if (end == std::string::npos) { end = names.size(); }
				const std::string one = names.substr(start, end - start);
				if (!params.empty()) { params += ", "; passed += ", "; }
				params += "auto& " + one;
				passed += one;
				start = end + 1;
			}
			entry.unit = resolved.value() + "#template(" + names + ")";
			entry.source = "(" + params + ") => template(R\"jai_template(" + resolved.value() + ")jai_template\"" + (passed.empty() ? "" : ", " + passed) + ");\n";
		}
		if (entry.function) {
			if (engine_access::template_unit_current(e, entry.unit, entry.source)) { return *entry.function; }
			if (entry.failed && engine_access::stamps_stand(e, entry.failed_files)) { return *entry.function; }
		}
		// a failure is held against the files the failing load read, each under the stamp its text was loaded with; a
		// load that met a file that never read whole reads nothing to hold, so the next render tries again
		std::vector<source_stamp> read;
		bool unsettled = false;
		R made = engine_access::run_template_unit(e, entry.unit, entry.source, read, unsettled);
		if (!made) {
			if (entry.function) {
				if (unsettled) { return *entry.function; }
				entry.failed = !read.empty();
				entry.failed_files = std::move(read);
			}
			return made;
		}
		entry.function = std::move(made.value());
		entry.failed = false;
		entry.failed_files.clear();
		return *entry.function;
	}, serial);
}

} // namespace jai::detail::template_library
