#pragma once

#include <jaiscript/testing/foundry.hpp>

#include <string>

namespace jai::foundry::tests {

// The expected value of a program that raises on every backend with one text, where the text itself is another test's
inline constexpr const char* k_raises = "<raises>";

// Whether an answer is the error a helper's catch wrote down, or holds the refusal of a step that so never ran
inline bool raised(const std::string& a_answer) {
	return a_answer.starts_with("throw:") || a_answer.starts_with("raised: ") || a_answer.starts_with("ERROR: ") || a_answer.find("static check failed") != std::string::npos;
}

// The value a program gives. A test that names none ("") still has to reach one: two backends that raise one error agree on nothing the test is about
inline void check_answer(const std::string& a_expected, const std::string& a_answer, const std::string& a_what) {
	if (a_expected == k_raises || a_expected.empty()) {
		check_true(raised(a_answer) == !a_expected.empty(), a_what + (a_expected.empty() ? ": no value is given and the program raises " : ": the program answers ") + a_answer.substr(0, 600));
	} else {
		check_eq(a_expected, a_answer, a_what);
	}
}

}
