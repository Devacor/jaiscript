#pragma once

#include <jaiscript/core/engine.hpp>
#include <jaiscript/properties/observable_property.hpp>
#include <jaiscript/properties/property_manager.hpp>
#include <jaiscript/serialization/convenience.hpp>
#include <jaiscript/detail/engine_access.hpp>
#include <map>
#include <type_traits>
#include <bit>
#include <array>

namespace jai::replication::detail {

struct staged_field {
    virtual ~staged_field() = default;
    virtual void apply() = 0;
    virtual void undo() = 0;
    virtual void notify() {}
};

struct sample {
    std::string bytes;
    std::uint64_t revision;
    virtual ~sample() = default;
    sample(std::string data, std::uint64_t stamp) : bytes(std::move(data)), revision(stamp) {}
};
using saved = std::shared_ptr<const sample>;
struct field {
    virtual ~field() = default;
    virtual saved capture(engine&, void*, const saved&, std::uint64_t) const = 0;
    virtual std::unique_ptr<staged_field> stage(engine&, void*, const std::string&) const = 0;
};

// Only compare types whose equality accounts for their entire serialized value.
template<class T> inline constexpr bool exact_value =
    std::is_integral_v<T> || std::is_enum_v<T> || std::is_same_v<T,std::string>;
template<class T, class A> inline constexpr bool exact_value<std::vector<T,A>> = exact_value<T>;
template<class K, class V, class C, class A>
inline constexpr bool exact_value<std::map<K,V,C,A>> = exact_value<K> && exact_value<V>;

template<class T>
struct typed_sample final : sample {
    T value;
    typed_sample(const T& v, std::string bytes, std::uint64_t stamp)
        : sample(std::move(bytes),stamp), value(v) {}
};

template<class T>
saved observe(engine& e, const T& value, const saved& previous, std::uint64_t revision) {
    if constexpr (exact_value<T> || std::is_floating_point_v<T>) {
        if (auto old=dynamic_cast<const typed_sample<T>*>(previous.get())) {
            if constexpr (std::is_floating_point_v<T>) {
                using bits = std::array<std::byte,sizeof(T)>;
                if (std::bit_cast<bits>(old->value)==std::bit_cast<bits>(value)) return previous;
            } else if (old->value==value) return previous;
        }
        return std::make_shared<typed_sample<T>>(value,jai::to_binary_string(e,value),revision);
    } else {
        auto bytes=jai::to_binary_string(e,value);
        if (previous && previous->bytes==bytes) return previous;
        return std::make_shared<sample>(std::move(bytes),revision);
    }
}

template<class T, bool Observed>
struct owner_change final : staged_field {
    using storage = std::conditional_t<Observed, observable_property<T>, property<T>>;
    storage& target;
    T next;
    owner_change(storage& p, T value) : target(p), next(std::move(value)) {}
    void apply() override {
        using std::swap;
        swap(target.get(), next);
    }
    void undo() override { apply(); }
    void notify() override {
        if constexpr (Observed) {
            if (next != target.get()) target.on_change_.emit(next, target.get());
        }
    }
};

template<class T, bool Observed>
const field* owned_field() {
    struct route final : field {
        saved capture(engine& e, void* p, const saved& previous, std::uint64_t revision) const override {
            return observe(e,*static_cast<property_base*>(p)->value_as<T>(),previous,revision);
        }
        std::unique_ptr<staged_field> stage(engine& e, void* p, const std::string& bytes) const override {
            using change = owner_change<T,Observed>;
            auto* target = dynamic_cast<typename change::storage*>(static_cast<property_base*>(p));
            if (!target) throw std::logic_error("Replication property type mismatch");
            return std::make_unique<change>(*target, jai::from_binary_string<T>(e, bytes));
        }
    };
    static const route instance;
    return &instance;
}

template<class T, class G, class S>
std::shared_ptr<const field> bound_field(G getter, S setter) {
    using value = std::remove_cvref_t<std::invoke_result_t<const G&, T&>>;
    static_assert(std::is_member_object_pointer_v<S> || std::is_invocable_v<const S&,T&,value&>,
        "A replicated property requires a writable setter");
    struct change final : staged_field {
        T& target;
        S write;
        value before, next;
        change(T& obj, S set, value old, value v)
            : target(obj), write(std::move(set)), before(std::move(old)), next(std::move(v)) {}
        void store(value& v) {
            if constexpr (std::is_member_object_pointer_v<S>) target.*write = std::move(v);
            else std::invoke(write, target, v);
        }
        void apply() override { store(next); }
        void undo() override { store(before); }
    };
    struct route final : field {
        G read;
        S write;
        route(G get, S set) : read(std::move(get)), write(std::move(set)) {}
        saved capture(engine& e, void* p, const saved& previous, std::uint64_t revision) const override {
            return observe(e,std::invoke(read, *static_cast<T*>(p)),previous,revision);
        }
        std::unique_ptr<staged_field> stage(engine& e, void* p, const std::string& bytes) const override {
            auto& obj=*static_cast<T*>(p);
            return std::make_unique<change>(obj,write,std::invoke(read,obj),jai::from_binary_string<value>(e,bytes));
        }
    };
    return std::make_shared<const route>(std::move(getter), std::move(setter));
}

// Cache routes, never the addresses of the instance used to discover them.
using base_path = std::vector<void* (*)(void*)>;
struct binding {
    const field* route;
    std::shared_ptr<const field> keep;
    base_path path;
    std::type_index owned_type = typeid(void);

    template<class T>
    void* resolve(T& obj, const std::string& key) const {
        if constexpr (requires { obj.find_owned_property(key); }) {
            if (owned_type!=typeid(void)) {
                auto* live=obj.find_owned_property(key);
                if (!live || live->value_type_id()!=owned_type) throw std::logic_error("Missing replicated property: "+key);
                return live;
            }
        }
        void* result=&obj;
        for (auto cast : path) result=cast(result);
        return result;
    }
};
using bindings = std::map<std::string,binding>;

inline void external_fields(engine& e, std::type_index type, base_path& path, bindings& result) {
    auto cls=jai::detail::engine_access::get_class_definition_by_type(e,type);
    if (!cls) return;
    auto* meta=jai::detail::engine_access::get_serialization_registry(e).get_class_metadata(cls->get_name());
    if (!meta) return;
    for (const auto& base : meta->bases) {
        path.push_back(base.upcast);
        external_fields(e,base.type,path,result);
        path.pop_back();
    }
    for (const auto& p : meta->properties) {
        if (p.replication_route) result[p.name]={p.replication_route.get(),p.replication_route,path};
    }
}

template<class T>
struct layout {
    bindings fields;
    std::string name;
    void build(engine& e, std::string type) {
        bindings result;
        base_path path;
        external_fields(e,typeid(T),path,result);
        if constexpr (requires(T& obj) { obj.reflection(); }) {
            for (auto* p : type_registry::instance().all_properties<T>()) {
                if (p->replication_route) result[p->name]={p->replication_route,{},{},p->value_type_id};
                else if (auto it=result.find(p->name); it!=result.end() && it->second.owned_type!=typeid(void)) result.erase(it);
            }
        }
        if (result.empty()) throw std::logic_error("Type has no replicated properties: "+type);
        fields.swap(result);
        name=std::move(type);
    }
};
}
