#pragma once

#include <string>
#include <vector>

namespace echo {

bool decode_file(const std::string& path, std::vector<float>& out, double& rate);
bool decode_memory(const unsigned char* data, size_t size, std::vector<float>& out, double& rate);

}  // namespace echo
