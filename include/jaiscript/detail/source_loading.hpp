#pragma once

#ifndef __JAISCRIPT_DETAIL_SOURCE_LOADING_HPP__
#define __JAISCRIPT_DETAIL_SOURCE_LOADING_HPP__

// What the engine's one source loader hands back (engine.cpp implementation::load_source, reached through
// engine_access::load_source): a file's bytes with the stamp of exactly those bytes. Everything that reads a source file
// (execute_file, import, include, a file spliced into a function body, a template, the checker's gather) loads it there, and
// every stamp the engine remembers is one this loader returned with the bytes it was remembered for.

#include <jaiscript/core/types.hpp>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace jai::detail {

	// the reads a load tries before it gives the file up as unsettled
	inline constexpr int k_source_load_tries = 4;

	// What the caller parses. text: what the platform's text mode reads, as a script always was (on Windows a "\r\n" is one
	// '\n' and the text ends at a Ctrl-Z; elsewhere the bytes). binary: the bytes, as a template and a file spliced into a
	// function body always were. One file read both ways is one read of its bytes.
	enum class source_mode : uint8_t { text, binary };

	// The stamp of a text the loader returned. A file the stamp source cannot stamp loads unstamped, and is never remembered.
	struct text_stamp {
		uint64_t mtime = 0;
		uint64_t size = 0;
		bool stamped = false;
	};

	// The source a bite was parsed from: its byte count and a 64-bit hash of its bytes. A disk sibling is valid only for
	// the source whose identity equals the one it records (never by an mtime ordering); a bite saved without a source
	// records the empty identity, which no source text has.
	struct jaibite_source_identity {
		uint64_t size = 0;
		uint64_t hash = 0;
		bool operator==(const jaibite_source_identity&) const = default;
	};
	// Each step is a bijection of the running state for a fixed word and of the word for a fixed state, so two texts of
	// one length that differ in a single word never collide.
	inline jaibite_source_identity jaibite_identity_of(std::string_view source) {
		const auto* p = reinterpret_cast<const unsigned char*>(source.data());
		const size_t n = source.size();
		uint64_t h = 0x9E3779B97F4A7C15ull ^ n;
		const auto step = [&h](uint64_t w) { h = (h ^ w) * 0xBF58476D1CE4E5B9ull; h ^= h >> 31; };
		size_t i = 0;
		for (; i + 8 <= n; i += 8) { uint64_t w; std::memcpy(&w, p + i, 8); step(w); }
		uint64_t tail = uint64_t(n - i) << 56;
		for (size_t k = 0; i + k < n; ++k) { tail |= uint64_t(p[i + k]) << (8 * k); }
		step(tail);
		h ^= h >> 30; h *= 0x94D049BB133111EBull; h ^= h >> 31;
		return { uint64_t(n) + 1, h };
	}

	// A file under the stamp its bytes were loaded with; a zero stamp is one no file carries, so it always reads as moved. A
	// file a parse spliced also carries its bytes' identity, which its unit's cache file records; so does a unit's file a
	// generic instance was made from, whose identity is that of the unit's text (text)
	struct source_stamp {
		std::string path;
		uint64_t mtime = 0;
		uint64_t size = 0;
		jaibite_source_identity identity;
		bool text = false;
	};

	struct loaded_source {
		// missing: the file cannot be opened. unsettled: its stamp moved during every read, so no read stands for a version
		// of the file; nothing is parsed, run or remembered from it.
		enum class state : uint8_t { loaded, missing, unsettled };
		state status = state::missing;
		text_stamp stamp;
		std::string text;
	};

	// The error of a file that never settled, the same text wherever it was being loaded
	std::string unsettled_source_text(const std::string& a_path);

	// A first load raises it as the load's error; a reload that meets it keeps the code it had and tries again on its next pass
	class source_unsettled : public runtime_error {
	public:
		explicit source_unsettled(const std::string& a_path) : runtime_error(unsettled_source_text(a_path)), path_(a_path) {}
		const std::string& path() const noexcept { return path_; }

	private:
		std::string path_;
	};

}

#endif
