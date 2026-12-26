#include <jaiscript/detail/construction.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/class_registry.hpp>
#include <jaiscript/core/runtime_errors.hpp>
#include <jaiscript/detail/aggregate_init.hpp>
#include <jaiscript/detail/arg_capture.hpp>
#include <jaiscript/detail/parallel_transform.hpp>
#include <jaiscript/detail/ref_lvalue.hpp>
#include <jaiscript/vm/vm_compiler.hpp>

namespace jai::detail {

static void stamp_literal_field(class_instance& instance, const script_class_definition& cls, uint64_t field_id, const expression* initializer, engine* eng) {
	if (auto value = cls.constant_initializer_value(field_id, initializer, eng)) {
		instance.set_field(field_id, std::move(*value));
	} else {
		instance.set_field(field_id, script_value(std::monostate{}, eng));
	}
}

void stamp_literal_field_initializers(class_instance& instance, const script_class_definition& cls, bool skip_parent_recursion, engine* eng) {
	if (!skip_parent_recursion) {
		for (const auto& parent : cls.get_parent_classes()) {
			if (parent && parent->is_script_class()) {
				stamp_literal_field_initializers(instance, static_cast<const script_class_definition&>(*parent), false, eng);
			}
		}
	}
	for (const auto& [field_id, initializer_ast] : cls.get_field_initializer_asts()) {
		if (initializer_ast) { stamp_literal_field(instance, cls, field_id, initializer_ast.get(), eng); }
	}
}

script_class_definition* declared_value_class(const script_class_definition& level, const type_info& named, engine& eng) {
	const std::shared_ptr<environment> scope = level.namespace_scope() ? level.namespace_scope() : engine_access::get_global_environment(eng);
	const auto symbol = engine_access::get_symbolizer(eng)->find(named.type_name);
	const script_value* const cell = scope && symbol ? scope->get_value_ptr(*symbol) : nullptr;
	const auto* const thunk = cell && cell->raw_storage_index() == script_value::TYPEID_FUNCTION ? cell->unchecked_as_function().target<script_callable_thunk>() : nullptr;
	class_definition* const found = thunk && thunk->payload.kind == script_callable::kind_type::constructor ? thunk->payload.cls().get() : nullptr;
	return found && found->is_script_class() ? static_cast<script_class_definition*>(found) : nullptr;
}

namespace {
using default_step = script_class_definition::default_step;
using default_plan = script_class_definition::default_plan;
constexpr uint32_t k_nested_defaults = 16;

// The class a declaration `T field;` of the level constructs, when neither that construction nor the end of what it leaves runs code: no destructor of
// its own (a native default holds no object but such a one), not abstract, a chain of native initializers, and no constructor or a public one that
// takes and does nothing
script_class_definition* plain_value_class(const script_class_definition& level, const type_info& named, engine& eng, uint32_t& depth) {
	script_class_definition* const found = declared_value_class(level, named, eng);
	if (!found || !found->abstract_text().empty() || found->chain_declares_destructor(eng)) { return nullptr; }
	auto& cls = *found;
	const auto& ctors = cls.get_constructor_asts();
	const auto taken = std::find_if(ctors.begin(), ctors.end(), [](const auto& ctor) { return ctor && ctor->parameters.empty(); });
	if (!ctors.empty()) {
		if (taken == ctors.end()) { return nullptr; }
		const function_decl& ctor = **taken;
		if (cls.constructor_is_private(&ctor) || !ctor.initializers.empty() || ctor.is_coroutine || !ctor.body || !ctor.body->declarations.empty()) { return nullptr; }
	}
	const default_plan* const plan = default_plan_of(cls, eng);
	if (!plan || !plan->native || plan->depth >= k_nested_defaults) { return nullptr; }
	depth = plan->depth + 1;
	return &cls;
}

// `math::K()` as a declaration without an initializer spells it (parser::math_constructor_call)
bool spells_math_default(const expression& init, script_value_type kind) {
	const auto* const call = init.get_type() == node_type::call_expr ? static_cast<const call_expr*>(&init) : nullptr;
	const auto* const callee = call && call->arguments.empty() && call->callee->get_type() == node_type::member_expr ? static_cast<const member_expr*>(call->callee.get()) : nullptr;
	return callee && callee->is_static && callee->object && callee->object->get_type() == node_type::identifier_expr &&
	       static_cast<const identifier_expr&>(*callee->object).name == "math" && callee->member == std::string_view(math_type_name(kind)).substr(6);
}

default_step::kind native_default(default_step& step, const script_class_definition& level, const expression& init, engine& eng, uint32_t& depth) {
	using kind = default_step::kind;
	step.declared = level.get_field_declared_type(step.field);
	const type_info* const declared = step.declared.get();
	if (level.literal_initializer_stamps(step.field, &init)) {
		std::optional<script_value> value = level.constant_initializer_value(step.field, &init, &eng);
		if (value && !value->is_null() && declared && declared->base_type != script_value_type::jai_any_type) { value = field_store_convert_no_script(*value, step.declared, &eng); }
		if (!value) { return kind::none; }
		step.value = std::move(*value);
		return kind::constant;
	}
	if (!declared || declared->is_enum) { return kind::none; }
	switch (init.get_type()) {
	case node_type::array_literal_expr:
		return declared->base_type == script_value_type::jai_array_type && static_cast<const array_literal_expr&>(init).elements.empty() ? kind::array : kind::none;
	case node_type::map_literal_expr:
		return declared->base_type == script_value_type::jai_map_type && static_cast<const map_literal_expr&>(init).entries.empty() ? kind::map : kind::none;
	case node_type::call_expr:
		return is_math_type(declared->base_type) && spells_math_default(init, declared->base_type) ? kind::math : kind::none;
	case node_type::identifier_expr: {
		// the name resolves past every member to the program scope's one cell of it, a scalar const of the field's own kind
		step.symbol = static_cast<const identifier_expr&>(init).symbol_id;
		const script_value* const cell = level.namespace_scope() || step.symbol == UINT64_MAX ? nullptr : vm::vm_compiler::program_const_cell(eng, step.symbol, true);
		return cell && cell->type() == declared->base_type && vm::vm_compiler::program_read_proven(&level, step.symbol, &eng, engine_access::get_symbolizer(eng)) ? kind::program_const : kind::none;
	}
	case node_type::new_expr: {
		const auto& made = static_cast<const new_expr&>(init);
		if (!made.arguments.empty() || !made.type || declared->base_type != script_value_type::jai_object_type || declared->type_name.empty() ||
		    made.type->type_name != declared->type_name) { return kind::none; }
		step.value_class = plain_value_class(level, *declared, eng, depth);
		return step.value_class ? kind::object : kind::none;
	}
	default: return kind::none;
	}
}

void add_default_steps(default_plan& plan, const script_class_definition& cls, const script_class_definition& level, engine& eng) {
	for (const auto& parent : level.get_parent_classes()) {
		if (parent && parent->is_script_class()) { add_default_steps(plan, cls, static_cast<const script_class_definition&>(*parent), eng); }
	}
	plan.own = plan.steps.size();
	for (const auto& [id, init] : level.get_field_initializer_asts()) {
		if (!init) { continue; }
		default_step step;
		step.field = id;
		step.slot = cls.field_slot(id);
		uint32_t depth = 0;
		if (step.slot != class_definition::k_no_field_slot) { step.makes = native_default(step, level, *init, eng, depth); }
		plan.depth = std::max(plan.depth, depth);
		plan.steps.push_back(std::move(step));
	}
}

bool make_steps(class_instance& instance, const default_step* step, const default_step* const end, engine& eng) {
	using kind = default_step::kind;
	const bool in_region = engine_access::parallel_region_active(eng);
	for (; step != end; ++step) {
		script_value* const cell = instance.field_slot_value(step->slot);
		if (step->makes == kind::constant && step->value.trivially_copies() && cell && cell->trivially_copies()) {
			cell->assign_trivial(step->value);
			continue;
		}
		script_value made(std::monostate{}, &eng);
		switch (step->makes) {
		case kind::constant: made = in_region ? region_field_default(step->value, &eng) : step->value; break;
		case kind::program_const: {
			const std::shared_ptr<environment> root = engine_access::get_global_environment(eng);
			const script_value* const held = root ? root->get_own_value_ptr(step->symbol) : nullptr;
			std::optional<script_value> stored = held ? field_store_convert_no_script(*held, step->declared, &eng) : std::nullopt;
			if (!stored) { return false; }
			made = std::move(*stored);
			break;
		}
		case kind::math: made = math::construct(step->declared->base_type, nullptr, 0, &eng).value(); break;
		case kind::array: {
			const type_info_ptr element = step->declared->element_type();
			const bool open = !element || element->base_type == script_value_type::jai_any_type;
			made = script_value::make_array(open ? type_info_ptr{} : element, &eng, 0);
			if (!open) { made.set_type_info(step->declared); }
			break;
		}
		case kind::map: {
			const type_info_ptr key = step->declared->key_type(), value = step->declared->value_type();
			made = script_value::make_map(nullptr, nullptr, &eng);
			if ((key && key->base_type != script_value_type::jai_any_type) || (value && value->base_type != script_value_type::jai_any_type)) { made.set_type_info(step->declared); }
			break;
		}
		case kind::object: {
			strong_ptr<class_instance> object = step->value_class->create_instance();
			class_instance& held = *object;
			made = script_value::make_class_object(*step->value_class, std::move(object), &eng);
			if (!held.seeded_from_plan() && !make_defaults(held, *step->value_class, eng)) { return false; }
			declared_stamp(made, step->declared);
			break;
		}
		default: return false;
		}
		if (!cell) {
			instance.set_field_unchecked(step->field, made);
		} else if (cell->is_reference()) {
			cell->deref() = std::move(made);
		} else {
			*cell = std::move(made);
		}
	}
	return true;
}
}

const default_plan* default_plan_of(const script_class_definition& cls, engine& eng) {
	default_plan& plan = cls.default_plan_memo();
	const uint64_t epoch = engine_access::definition_epoch(eng), version = cls.plan_version();
	if (plan.epoch == epoch && plan.version == version) [[likely]] { return &plan; }
	if (engine_access::parallel_region_active(eng) || native_stack_low()) { return nullptr; }
	plan = default_plan{};
	plan.epoch = epoch;   // a class that holds itself by value finds its own plan here: not native
	plan.version = version;
	add_default_steps(plan, cls, cls, eng);
	plan.native = !cls.base_needs_construction() && std::none_of(plan.steps.begin(), plan.steps.end(), [](const default_step& step) { return step.makes == default_step::kind::none; });
	return &plan;
}

bool make_defaults(class_instance& instance, const script_class_definition& cls, engine& eng) {
	const default_plan* const plan = default_plan_of(cls, eng);
	return plan && plan->native && make_steps(instance, plan->steps.data(), plan->steps.data() + plan->steps.size(), eng);
}

bool make_own_defaults(class_instance& instance, const script_class_definition& cls, size_t first, size_t count, engine& eng) {
	const default_plan* const plan = default_plan_of(cls, eng);
	if (!plan || plan->own + first + count > plan->steps.size()) { return false; }
	const default_step* const begin = plan->steps.data() + plan->own + first;
	return make_steps(instance, begin, begin + count, eng);
}

std::vector<field_initialization> constructor_field_plan(const script_class_definition& level, const function_decl& ctor,
                                                         const string_symbolizer& symbols, bool own_initializers) {
	std::vector<std::pair<uint64_t, const constructor_initializer*>> listed;
	for (const auto& init : ctor.initializers) {
		if (init.kind != constructor_initializer::kind_t::field) { continue; }
		if (const auto id = symbols.find(init.target)) { listed.emplace_back(*id, &init); }
	}
	std::vector<field_initialization> result;
	for (uint64_t id : level.field_order()) {
		if (level.has_static_field(id)) { continue; }
		const auto named = std::find_if(listed.begin(), listed.end(), [id](const auto& entry) { return entry.first == id; });
		if (named != listed.end()) {
			result.push_back({id, named->second->value, true});
		} else if (own_initializers) {
			if (expression_ptr own = level.get_field_initializer_ast(id)) { result.push_back({id, std::move(own), false}); }
		}
	}
	return result;
}

void construction_host::open_scope(construction_scope& scope, const std::shared_ptr<environment>& definition_env, const script_value& this_value,
                                   script_class_definition* level) {
	scope.env = std::make_shared<environment>(definition_env, env_symbols);
	scope.env->define(symbols->get_this_id(), this_value);
	scope.env->set_access_context(level);
}

std::shared_ptr<environment> initializer_environment(script_class_definition& cls, const script_value& this_value, engine& eng, string_symbolizer* symbols) {
	auto result = std::make_shared<environment>(cls.namespace_scope() ? cls.namespace_scope() : engine_access::get_global_environment(eng), symbols);
	result->define(engine_access::get_symbolizer(eng)->get_this_id(), this_value);
	result->set_access_context(&cls);
	return result;
}

checked_result<void> bind_placeless_reference_argument(engine* eng, const function_decl& ctor, size_t i, script_value& arg, bool may_prove) {
	const parameter& param = ctor.parameters[i];
	if (arg.is_reference() || borrows_host_object(arg)) { return {}; }
	if (is_string_reference_temporary(param, arg) || param.is_const ||
	    (eng && ref_parameter_takes_temporary(*eng, ctor.parameters, ctor.body.get(), i, may_prove))) {
		arg = make_reference_argument_temporary(param, arg, eng);
		return {};
	}
	return non_lvalue_argument_error(param, ctor.name, eng ? engine_access::get_symbolizer(*eng) : nullptr);
}

// A declared constructor takes one argument of the class itself
static bool constructs_from_itself(const script_class_definition& cls) {
	const auto& ctors = cls.get_constructor_asts();
	return std::any_of(ctors.begin(), ctors.end(), [&](const auto& ctor) {
		if (ctor->parameters.empty() || !arity_accepts(ctor->parameters, 1)) { return false; }
		const type_info* first = ctor->parameters[0].type.get();
		if (first && first->base_type == script_value_type::jai_reference_type) { first = first->type_params.empty() ? nullptr : first->type_params[0].get(); }
		return first && first->base_type == script_value_type::jai_object_type && first->type_name == cls.get_name();
	});
}

bool copy_may_answer(const script_class_definition& cls, const script_value& a) { return prvalue_of_class(a, cls) || !constructs_from_itself(cls); }

JAI_NOINLINE bool implicit_copy_takes(const script_class_definition& cls, const script_value* args, size_t argc, engine* eng) {
	if (argc != 1 || !is_instance_of_class(args[0], cls, true) || constructs_from_itself(cls)) { return false; }
	const auto& ctors = cls.get_constructor_asts();
	const std::shared_ptr<function_decl>& implicit = cls.implicit_copy_constructor();
	std::vector<std::shared_ptr<function_decl>> candidates;
	candidates.reserve(ctors.size() + 1);
	candidates.insert(candidates.end(), ctors.begin(), ctors.end());
	candidates.push_back(implicit);
	const auto verdict = score_declarations(candidates, args, argc, eng);
	return verdict.best && !verdict.rival && *verdict.best == implicit;
}

JAI_NOINLINE std::optional<checked_result<script_value>> implicit_copy_construction(const script_class_definition& cls, const std::vector<script_value>& args,
                                                                                    engine* eng) {
	if (prvalue_of_class(args[0], cls)) { return args[0]; }
	if (!implicit_copy_takes(cls, args.data(), args.size(), eng)) { return std::nullopt; }
	return copy_of_instance(args[0]);
}

JAI_NOINLINE std::optional<error_propagator> refuse_cdtor_call(class_instance* instance, uint64_t name_id) {
	if (!instance) { return std::nullopt; }
	auto phase = instance->dispatch_phase();
	if (phase == class_instance::cdtor_phase::none && instance->construction_pending()) { phase = class_instance::cdtor_phase::construction; }
	const class_definition* level = instance->get_class_definition();
	engine* eng = instance->get_engine();
	if (phase == class_instance::cdtor_phase::none || !level || !eng || level->method_ptr(name_id) != nullptr) { return std::nullopt; }
	for (const auto& [name, cls] : engine_access::get_class_registry(*eng).script_classes_) {
		if (cls.get() == level || !cls->derives_from(level) || cls->method_ptr(name_id) == nullptr) { continue; }
		return error_propagator{make_error_code(runtime_error_code::member_not_found),
			phase == class_instance::cdtor_phase::construction ? k_call_under_construction : k_call_under_destruction,
			name_id, level->get_type_id()};
	}
	return std::nullopt;
}

}

namespace jai {

bool script_class_definition::picks_implicit_copy() const {
	engine* const eng = get_engine();
	const uint64_t epoch = eng ? detail::engine_access::class_definition_epoch(*eng) : UINT64_MAX;
	if (picks_copy_epoch_ == epoch) { return eng && picks_copy_; }
	if (!memo_fill_outside_region()) { return false; }
	std::vector<const class_definition*> walked{this};
	const bool picks = !nocopy() && !detail::constructs_from_itself(*this) &&
	                   !any_field_type([&](const type_info_ptr& t) { return type_tree_runs_destructor(t, walked, 4); }) &&
	                   !classes_run_destructor(walked, 1, 4);
	picks_copy_epoch_ = epoch;
	picks_copy_ = picks;
	return picks;
}

}
