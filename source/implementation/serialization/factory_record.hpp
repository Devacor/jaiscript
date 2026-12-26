#pragma once

#include <jaiscript/serialization/serialization_metadata.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace jai::serialization {

// A binding's deserialization factory over a record already read, its property names beside their values: the binary reader
// lends its user context and shared-pointer ids (base), a script load lends none
script_value construct_through_factory(engine* eng, binary_archive_reader* base, const class_metadata& metadata, const std::vector<std::string>& names,
                                       const std::vector<script_value>& values, uint32_t version);

}
