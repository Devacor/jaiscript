#pragma once
#include <memory>
#include <string>

namespace jai {
class engine;
enum class property_attributes : unsigned char { none = 0, observable = 1, replicated = 2, rollback_reserved = 4, versioned = 8 };
inline constexpr auto observable = property_attributes::observable;
inline constexpr auto replicated = property_attributes::replicated;
constexpr property_attributes operator|(property_attributes a, property_attributes b) noexcept {
    return static_cast<property_attributes>(static_cast<unsigned>(a) | static_cast<unsigned>(b));
}
namespace replication::detail {
    struct field;
    template<class Owner, class Route = field>
    constexpr void require_fields() {
        static_assert(requires { sizeof(Route); }, "Replicated properties require #include <jaiscript/replication/pool.hpp> before use");
    }
    template<class T, bool Observed> struct owner_change;
    template<class T, bool Observed> const field* owned_field();
    template<class T, class G, class S> std::shared_ptr<const field> bound_field(G, S);
}
}
