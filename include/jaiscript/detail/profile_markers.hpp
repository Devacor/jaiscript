#pragma once

#ifndef __JAISCRIPT_DETAIL_PROFILE_MARKERS_HPP__
#define __JAISCRIPT_DETAIL_PROFILE_MARKERS_HPP__

#include <jaiscript/core/value.hpp>
#include <jaiscript/detail/builtin_methods.hpp>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

// The script profiler's markers (library-internal): profile::scoped(name), profile::count(name[, n]) and the profile::section
// type, registered on every engine and inert unless the host profiles (docs/site/guide/22-profiling.html)
namespace jai {
	class engine;
	class environment;
}

namespace jai::detail {

	struct profile_state;

	// The entries profile::scoped and profile::count hold: a named type, so the vm's compiler can tell the namespace still holds
	// the library's
	struct profile_marker_entry {
		engine* eng = nullptr;
		bool scoped = false;
		checked_result<script_value> call(const script_value* a_args, size_t a_count) const;
		checked_result<script_value> operator()(const std::vector<script_value>& a_args) const { return call(a_args.data(), a_args.size()); }
	};

	void register_profile_markers(engine& a_engine);

	// profile::section's methods (stop, start): both backends dispatch a member of a section value here
	struct profile_section_methods {
		uint64_t stop_id = 0;
		uint64_t start_id = 0;
		builtin_method stop;
		builtin_method start;
	};
	// the method a section's member names, null for any other member
	const builtin_method* profile_section_method(const engine& a_engine, uint64_t a_member);

	// profile::scoped as its entry runs it, on the calling backend's state: a running section's handle while the engine profiles, else
	// an inert one (the engine's one, or a parallel worker's own: a worker's values are its thread's)
	script_value profile_scoped(engine& a_engine, std::string_view a_name);
	// the same in place, on a state the caller holds (null: not profiling); site: a literal name's site, which memoizes its row
	script_value profile_scoped(engine& a_engine, const std::shared_ptr<profile_state>& a_state, std::string_view a_name, const void* a_site);
	void profile_count(engine& a_engine, std::string_view a_name, int64_t a_by);

} // namespace jai::detail

#endif // __JAISCRIPT_DETAIL_PROFILE_MARKERS_HPP__
