#include <jaiscript/testing/foundry.hpp>
#include <jaiscript/core/engine.hpp>
#include <jaiscript/core/dynamic_binder.hpp>
#include <jaiscript/serialization/archive_impl.hpp>
#include <jaiscript/serialization/binary_archive.hpp>
#include <jaiscript/serialization/json_archive.hpp>
#include <jaiscript/serialization/serialization_metadata.hpp>
#include <jaiscript/stdlib/stdlib.hpp>
#include <jaiscript/core/dynamic_binder_serialization.hpp>  // Must be included after dynamic_binder and archive headers
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace jai::foundry::tests {

// Mock context for dependency injection (a host's services context)
struct test_deserialization_context {
    std::string service_name = "TestService";
    int dependency_value = 42;
};

// Test class with non-default constructor requiring context
class context_required_object {
public:
    context_required_object(const std::string& service, int value)
        : service_name_(service), value_(value), initialized_(true) {}

    std::string get_service_name() const { return service_name_; }
    int get_value() const { return value_; }
    bool is_initialized() const { return initialized_; }

    void set_data(const std::string& data) { data_ = data; }
    std::string get_data() const { return data_; }

private:
    std::string service_name_;
    int value_;
    bool initialized_ = false;
    std::string data_;
};

// Test class with non-default constructor requiring archive pre-reading
class property_preread_object {
public:
    property_preread_object(const std::string& constructor_id, int constructor_value)
        : id_(constructor_id), constructor_value_(constructor_value) {}

    std::string get_id() const { return id_; }
    int get_constructor_value() const { return constructor_value_; }

    void set_name(const std::string& name) { name_ = name; }
    std::string get_name() const { return name_; }

private:
    std::string id_;
    int constructor_value_;
    std::string name_;
};

// Test class built from a float it keeps read-only
class float_built_object {
public:
    explicit float_built_object(double value) : value_(value) {}
    double get_value() const { return value_; }

private:
    double value_;
};

// Test class with both context and archive dependencies
class complex_object {
public:
    complex_object(const std::string& service, const std::string& preread_id)
        : service_name_(service), id_(preread_id) {}

    std::string get_service_name() const { return service_name_; }
    std::string get_id() const { return id_; }

    void set_value(int v) { value_ = v; }
    int get_value() const { return value_; }

private:
    std::string service_name_;
    std::string id_;
    int value_ = 0;
};

class factory_deserialization_tests : public suite {
public:
    factory_deserialization_tests() : suite("Factory Deserialization Tests") {}

    void forge_tests() override {
        test("context_only_factory", [this]() {
            auto eng = make_engine();

            // Register class with context-only factory
            dynamic_binder<context_required_object>(eng, "ContextRequiredObject")
                .method("get_service_name", &context_required_object::get_service_name)
                .method("get_value", &context_required_object::get_value)
                .method("is_initialized", &context_required_object::is_initialized)
                .method("set_data", &context_required_object::set_data)
                .method("get_data", &context_required_object::get_data)
                .property("data",
                    &context_required_object::get_data,
                    &context_required_object::set_data)
                .deserialization_factory<test_deserialization_context>([](test_deserialization_context* ctx) {
                    return std::make_shared<context_required_object>(ctx->service_name, ctx->dependency_value);
                })
                .build();

            // Create an object and serialize it
            auto original = std::make_shared<context_required_object>("OriginalService", 100);
            original->set_data("test_data");

            // Wrap in class_instance for serialization
            auto class_def = detail::engine_access::get_class_definition(*eng, "ContextRequiredObject");
            auto instance = class_def->create_instance();
            instance->set_native(script_value::make_cpp_object("ContextRequiredObject", class_def->get_type_id(), original, eng.get()));
            script_value obj_val = script_value::make_object("ContextRequiredObject", instance, eng.get());

            // Serialize to binary
            std::vector<uint8_t> buffer;
            serialization::binary_archive_writer writer(buffer, eng.get());
            writer.write_value(obj_val);

            // Deserialize with context
            test_deserialization_context ctx;
            ctx.service_name = "DeserializedService";
            ctx.dependency_value = 777;

            serialization::binary_archive_reader reader(buffer, eng.get());
            reader.set_user_context(&ctx);

            script_value loaded_val = reader.read_value();

            // Verify object was constructed with context values
            auto loaded_instance = loaded_val.as<strong_ptr<class_instance>>();
            auto loaded_obj = loaded_instance->get_cpp_object_as<context_required_object>();

            check_eq(loaded_obj->is_initialized(), true);
            check_eq(loaded_obj->get_service_name(), std::string("DeserializedService"));
            check_eq(loaded_obj->get_value(), 777);
            check_eq(loaded_obj->get_data(), std::string("test_data"));  // Property was hydrated
        });

        test("archive_only_factory", [this]() {
            auto eng = make_engine();

            // Register class with archive-only factory (pre-reads properties)
            dynamic_binder<property_preread_object>(eng, "PropertyPrereadObject")
                .method("get_id", &property_preread_object::get_id)
                .method("get_constructor_value", &property_preread_object::get_constructor_value)
                .method("get_name", &property_preread_object::get_name)
                .method("set_name", &property_preread_object::set_name)
                .property("id", &property_preread_object::get_id, nullptr)
                .property("constructor_value", &property_preread_object::get_constructor_value, nullptr)
                .property("name", &property_preread_object::get_name, &property_preread_object::set_name)
                .deserialization_factory([](serialization::any_archive_reader& archive) {
                    // Pre-read properties needed for construction
                    std::string id;
                    int value = 0;
                    if (archive.seek_property("id")) {
                        id = archive.read_string();
                    }
                    if (archive.seek_property("constructor_value")) {
                        value = archive.read_int32();
                    }
                    return std::make_shared<property_preread_object>(id, value);
                })
                .build();

            // Create an object and serialize it
            auto original = std::make_shared<property_preread_object>("obj_123", 456);
            original->set_name("TestObject");

            // Wrap in class_instance for serialization
            auto class_def = detail::engine_access::get_class_definition(*eng, "PropertyPrereadObject");
            auto instance = class_def->create_instance();
            instance->set_native(script_value::make_cpp_object("PropertyPrereadObject", class_def->get_type_id(), original, eng.get()));
            script_value obj_val = script_value::make_object("PropertyPrereadObject", instance, eng.get());

            // Serialize to binary
            std::vector<uint8_t> buffer;
            serialization::binary_archive_writer writer(buffer, eng.get());
            writer.write_value(obj_val);

            // Deserialize
            serialization::binary_archive_reader reader(buffer, eng.get());
            script_value loaded_val = reader.read_value();

            // Verify object was constructed with pre-read values
            auto loaded_instance = loaded_val.as<strong_ptr<class_instance>>();
            auto loaded_obj = loaded_instance->get_cpp_object_as<property_preread_object>();

            check_eq(loaded_obj->get_id(), std::string("obj_123"));
            check_eq(loaded_obj->get_constructor_value(), 456);
            check_eq(loaded_obj->get_name(), std::string("TestObject"));  // Property was hydrated
        });

        // a binding's factory constructs the type on a script from_json too, as the binary reader's load does (a type with no
        // zero-argument constructor is never built any other way): once, then the setters hydrate the rest (the read-only id and
        // constructor_value are skipped) and post_load sees them
        test("archive_only_factory_on_script_from_json", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            std::string log;
            dynamic_binder<property_preread_object>(eng, "PropertyPrereadObject")
                .method("get_id", &property_preread_object::get_id)
                .method("get_constructor_value", &property_preread_object::get_constructor_value)
                .method("get_name", &property_preread_object::get_name)
                .method("set_name", &property_preread_object::set_name)
                .property("id", &property_preread_object::get_id, nullptr)
                .property("constructor_value", &property_preread_object::get_constructor_value, nullptr)
                .property("name", &property_preread_object::get_name, &property_preread_object::set_name)
                .post_load_hook([&log](property_preread_object& self, int version) { log += "post_load(" + self.get_name() + ", " + std::to_string(version) + ") "; })
                .deserialization_factory([&log](serialization::any_archive_reader& archive) {
                    log += "factory ";
                    std::string id;
                    int value = 0;
                    if (archive.seek_property("id")) { id = archive.read_string(); }
                    if (archive.seek_property("constructor_value")) { value = archive.read_int32(); }
                    return std::make_shared<property_preread_object>(id, value);
                })
                .build();
            auto original = std::make_shared<property_preread_object>("obj_123", 456);
            original->set_name("TestObject");
            auto class_def = detail::engine_access::get_class_definition(*eng, "PropertyPrereadObject");
            auto instance = class_def->create_instance();
            instance->set_native(script_value::make_cpp_object("PropertyPrereadObject", class_def->get_type_id(), original, eng.get()));
            script_value obj_val = script_value::make_object("PropertyPrereadObject", instance, eng.get());

            eng->add_global("original", obj_val);
            check_true(eng->execute("to_json(original)").to_string().find("\"id\":\"obj_123\"") != std::string::npos, "the save holds the read-only id");
            eng->execute(R"(string describe(var back) { return back.get_id() + "|" + to_string(back.get_constructor_value()) + "|" + back.get_name(); })");
            for (const std::string load : {"from_json(to_json(original))", "from_binary(to_binary(original))", "from_json<PropertyPrereadObject>(to_json(original))",
                                           "from_binary<PropertyPrereadObject>(to_binary(original))"}) {
                log.clear();
                std::string got;
                try {
                    got = eng->execute("describe(" + load + ")").to_string();
                } catch (const std::exception& e) { got = std::string("threw: ") + e.what(); }
                check_eq(std::string("obj_123|456|TestObject"), got, load);
                check_eq(std::string("factory post_load(TestObject, 1) "), log, load);
            }
        });

        // a factory that throws fails a script from_json as it fails a from_binary: the same error, no object and no post_load, and
        // the engine's next loads run whole
        test("throwing_factory_on_script_loads", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            bool refuse = true;
            int post_loads = 0;
            dynamic_binder<property_preread_object>(eng, "PropertyPrereadObject")
                .method("get_id", &property_preread_object::get_id)
                .property("id", &property_preread_object::get_id, nullptr)
                .property("name", &property_preread_object::get_name, &property_preread_object::set_name)
                .post_load_hook([&post_loads](property_preread_object&) { ++post_loads; })
                .deserialization_factory([&refuse](serialization::any_archive_reader& archive) {
                    if (refuse) { throw serialization_error("the factory refuses"); }
                    std::string id;
                    if (archive.seek_property("id")) { id = archive.read_string(); }
                    return std::make_shared<property_preread_object>(id, 0);
                })
                .build();
            auto original = std::make_shared<property_preread_object>("obj_123", 456);
            auto class_def = detail::engine_access::get_class_definition(*eng, "PropertyPrereadObject");
            auto instance = class_def->create_instance();
            instance->set_native(script_value::make_cpp_object("PropertyPrereadObject", class_def->get_type_id(), original, eng.get()));
            eng->add_global("original", script_value::make_object("PropertyPrereadObject", instance, eng.get()));

            std::string got;
            try {
                got = eng->execute(R"(
                    var a = null;
                    var b = null;
                    string out = "";
                    try { a = from_json(to_json(original)); } catch (e) { out += "json: " + e + "|"; }
                    try { b = from_binary(to_binary(original)); } catch (e) { out += "binary: " + e + "|"; }
                    out + to_string(a == null) + " " + to_string(b == null);
                )").to_string();
            } catch (const std::exception& e) { got = std::string("threw: ") + e.what(); }
            check_eq(std::string("json: the factory refuses|binary: the factory refuses|true true"), got);
            check_eq(0, post_loads, "no post_load after a refused construction");
            refuse = false;
            try {
                got = eng->execute(R"(from_json(to_json(original)).get_id() + "|" + from_binary(to_binary(original)).get_id())").to_string();
            } catch (const std::exception& e) { got = std::string("threw: ") + e.what(); }
            check_eq(std::string("obj_123|obj_123"), got, "the next loads");
            check_eq(2, post_loads, "the next loads run their post_load");
        });

        // a factory reads from a script from_json's record what it reads from a from_binary's, a non-finite float included (JSON
        // writes it as {"$float": "inf"})
        test("non_finite_float_factory_on_script_loads", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            dynamic_binder<float_built_object>(eng, "FloatBuiltObject")
                .method("get_value", &float_built_object::get_value)
                .property("value", &float_built_object::get_value, nullptr)
                .deserialization_factory([](serialization::any_archive_reader& archive) {
                    double value = 0;
                    if (archive.seek_property("value")) { value = archive.read_float64(); }
                    return std::make_shared<float_built_object>(value);
                })
                .build();
            auto class_def = detail::engine_access::get_class_definition(*eng, "FloatBuiltObject");
            script_value saved = script_value::make_array(nullptr, eng.get());
            for (double value : {std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
                auto instance = class_def->create_instance();
                instance->set_native(script_value::make_cpp_object("FloatBuiltObject", class_def->get_type_id(), std::make_shared<float_built_object>(value), eng.get()));
                const_cast<std::vector<script_value>&>(saved.as_array()).push_back(script_value::make_object("FloatBuiltObject", instance, eng.get()));
            }
            eng->add_global("saved", saved);

            std::string got;
            try {
                got = eng->execute(R"(
                    string out = "";
                    for (var original : saved) {
                        out += to_string(from_json(to_json(original)).get_value()) + "/" + to_string(from_binary(to_binary(original)).get_value()) + " ";
                    }
                    out;
                )").to_string();
            } catch (const std::exception& e) { got = std::string("threw: ") + e.what(); }
            check_eq(std::string("inf/inf -inf/-inf nan/nan "), got);
        });

        // a load's post_load hooks wait for the whole load, from_binary's as from_json's: a refused factory later in the load leaves
        // the objects before it without theirs
        test("refused_factory_runs_no_sibling_post_load", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            int post_loads = 0;
            dynamic_binder<property_preread_object>(eng, "PropertyPrereadObject")
                .property("id", &property_preread_object::get_id, nullptr)
                .post_load_hook([&post_loads](property_preread_object&) { ++post_loads; })
                .deserialization_factory([](serialization::any_archive_reader& archive) {
                    std::string id;
                    if (archive.seek_property("id")) { id = archive.read_string(); }
                    if (id == "bad") { throw serialization_error("the factory refuses bad"); }
                    return std::make_shared<property_preread_object>(id, 0);
                })
                .build();
            auto class_def = detail::engine_access::get_class_definition(*eng, "PropertyPrereadObject");
            for (const std::string id : {"good", "bad"}) {
                auto instance = class_def->create_instance();
                instance->set_native(script_value::make_cpp_object("PropertyPrereadObject", class_def->get_type_id(), std::make_shared<property_preread_object>(id, 0), eng.get()));
                eng->add_global(id, script_value::make_object("PropertyPrereadObject", instance, eng.get()));
            }
            eng->execute(R"(
                string json_load() { try { from_json(to_json([good, bad])); } catch (e) { return "" + e; } return "loaded"; }
                string binary_load() { try { from_binary(to_binary([good, bad])); } catch (e) { return "" + e; } return "loaded"; }
            )");
            for (const std::string load : {"json_load()", "binary_load()"}) {
                post_loads = 0;
                std::string got;
                try {
                    got = eng->execute(load).to_string();
                } catch (const std::exception& e) { got = std::string("threw: ") + e.what(); }
                check_eq(std::string("the factory refuses bad"), got, load);
                check_eq(0, post_loads, load);
            }
        });

        // each post_load runs once the whole load is built and hydrated, from_binary's as from_json's: a hook sees its siblings' fields
        test("post_load_waits_for_the_whole_load", [this]() {
            auto eng = make_engine();
            jai::stdlib::register_all(eng);
            std::vector<std::shared_ptr<property_preread_object>> built;
            std::string log;
            dynamic_binder<property_preread_object>(eng, "PropertyPrereadObject")
                .property("id", &property_preread_object::get_id, nullptr)
                .property("name", &property_preread_object::get_name, &property_preread_object::set_name)
                .post_load_hook([&built, &log](property_preread_object& self) {
                    log += self.get_id() + " sees";
                    for (const auto& object : built) { log += " " + object->get_name(); }
                    log += "|";
                })
                .deserialization_factory([&built](serialization::any_archive_reader& archive) {
                    std::string id;
                    if (archive.seek_property("id")) { id = archive.read_string(); }
                    built.push_back(std::make_shared<property_preread_object>(id, 0));
                    return built.back();
                })
                .build();
            auto class_def = detail::engine_access::get_class_definition(*eng, "PropertyPrereadObject");
            for (const std::string id : {"a", "b"}) {
                auto object = std::make_shared<property_preread_object>(id, 0);
                object->set_name(id == "a" ? "A" : "B");
                auto instance = class_def->create_instance();
                instance->set_native(script_value::make_cpp_object("PropertyPrereadObject", class_def->get_type_id(), object, eng.get()));
                eng->add_global(id, script_value::make_object("PropertyPrereadObject", instance, eng.get()));
            }
            for (const std::string load : {"from_json(to_json([a, b])).size()", "from_binary(to_binary([a, b])).size()"}) {
                built.clear();
                log.clear();
                std::string got;
                try {
                    got = eng->execute(load).to_string();
                } catch (const std::exception& e) { got = std::string("threw: ") + e.what(); }
                check_eq(std::string("2"), got, load);
                check_eq(std::string("a sees A B|b sees A B|"), log, load);
            }
        });

        test("context_and_archive_factory", [this]() {
            auto eng = make_engine();

            // Register class with both context and archive dependencies
            dynamic_binder<complex_object>(eng, "ComplexObject")
                .method("get_service_name", &complex_object::get_service_name)
                .method("get_id", &complex_object::get_id)
                .method("get_value", &complex_object::get_value)
                .method("set_value", &complex_object::set_value)
                .property("service_name", &complex_object::get_service_name, nullptr)
                .property("id", &complex_object::get_id, nullptr)
                .property("value", &complex_object::get_value, &complex_object::set_value)
                .deserialization_factory<test_deserialization_context>(
                    [](test_deserialization_context* ctx, serialization::any_archive_reader& archive) {
                        // Get service from context, pre-read ID from archive
                        std::string id;
                        if (archive.seek_property("id")) {
                            id = archive.read_string();
                        }
                        return std::make_shared<complex_object>(ctx->service_name, id);
                    })
                .build();

            // Create an object and serialize it
            auto original = std::make_shared<complex_object>("OriginalService", "original_id");
            original->set_value(999);

            // Wrap in class_instance for serialization
            auto class_def = detail::engine_access::get_class_definition(*eng, "ComplexObject");
            auto instance = class_def->create_instance();
            instance->set_native(script_value::make_cpp_object("ComplexObject", class_def->get_type_id(), original, eng.get()));
            script_value obj_val = script_value::make_object("ComplexObject", instance, eng.get());

            // Serialize to binary
            std::vector<uint8_t> buffer;
            serialization::binary_archive_writer writer(buffer, eng.get());
            writer.write_value(obj_val);

            // Deserialize with context
            test_deserialization_context ctx;
            ctx.service_name = "NewService";

            serialization::binary_archive_reader reader(buffer, eng.get());
            reader.set_user_context(&ctx);

            script_value loaded_val = reader.read_value();

            // Verify object was constructed with both context and pre-read values
            auto loaded_instance = loaded_val.as<strong_ptr<class_instance>>();
            auto loaded_obj = loaded_instance->get_cpp_object_as<complex_object>();

            check_eq(loaded_obj->get_service_name(), std::string("NewService"));  // From context
            check_eq(loaded_obj->get_id(), std::string("original_id"));  // Pre-read from archive
            check_eq(loaded_obj->get_value(), 999);  // Hydrated after construction
        });
    }
};

} // namespace jai::foundry::tests

FOUNDRY_REGISTER(jai::foundry::tests::factory_deserialization_tests)
