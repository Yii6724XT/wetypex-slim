#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

inline void protobuf_varint(std::vector<unsigned char> &output,
                            uint64_t value) {
  while (value >= 0x80) {
    output.push_back(static_cast<unsigned char>(value) | 0x80);
    value >>= 7;
  }
  output.push_back(static_cast<unsigned char>(value));
}

inline void protobuf_string(std::vector<unsigned char> &output, unsigned field,
                            const std::string &value) {
  protobuf_varint(output, (field << 3) | 2);
  protobuf_varint(output, value.size());
  output.insert(output.end(), value.begin(), value.end());
}

inline void protobuf_uint(std::vector<unsigned char> &output, unsigned field,
                          uint64_t value) {
  protobuf_varint(output, field << 3);
  protobuf_varint(output, value);
}

inline std::string base64_encode(std::string_view input) {
  static constexpr char alphabet[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string output;
  output.reserve((input.size() + 2) / 3 * 4);
  for (size_t i = 0; i < input.size(); i += 3) {
    uint32_t value = static_cast<unsigned char>(input[i]) << 16;
    if (i + 1 < input.size())
      value |= static_cast<unsigned char>(input[i + 1]) << 8;
    if (i + 2 < input.size())
      value |= static_cast<unsigned char>(input[i + 2]);
    output.push_back(alphabet[(value >> 18) & 63]);
    output.push_back(alphabet[(value >> 12) & 63]);
    output.push_back(i + 1 < input.size() ? alphabet[(value >> 6) & 63] : '=');
    output.push_back(i + 2 < input.size() ? alphabet[value & 63] : '=');
  }
  return output;
}

inline bool protobuf_read_varint(const std::vector<unsigned char> &input,
                                 size_t &offset, uint64_t &value) {
  value = 0;
  for (unsigned shift = 0; shift < 64 && offset < input.size(); shift += 7) {
    unsigned char byte = input[offset++];
    value |= static_cast<uint64_t>(byte & 0x7f) << shift;
    if (!(byte & 0x80))
      return true;
  }
  return false;
}

inline std::string protobuf_string_field(
    const std::vector<unsigned char> &input, unsigned wanted) {
  size_t offset = 0;
  while (offset < input.size()) {
    uint64_t tag = 0, value = 0;
    if (!protobuf_read_varint(input, offset, tag))
      break;
    unsigned wire = tag & 7;
    if (wire == 0) {
      if (!protobuf_read_varint(input, offset, value))
        break;
    } else if (wire == 2) {
      if (!protobuf_read_varint(input, offset, value) ||
          value > input.size() - offset)
        break;
      if ((tag >> 3) == wanted)
        return std::string(
            reinterpret_cast<const char *>(input.data() + offset), value);
      offset += value;
    } else {
      break;
    }
  }
  return {};
}

inline uint64_t protobuf_uint_field(const std::vector<unsigned char> &input,
                                    unsigned wanted, uint64_t fallback) {
  size_t offset = 0;
  while (offset < input.size()) {
    uint64_t tag = 0, value = 0;
    if (!protobuf_read_varint(input, offset, tag))
      break;
    unsigned wire = tag & 7;
    if (wire == 0) {
      if (!protobuf_read_varint(input, offset, value))
        break;
      if ((tag >> 3) == wanted)
        return value;
    } else if (wire == 2) {
      if (!protobuf_read_varint(input, offset, value) ||
          value > input.size() - offset)
        break;
      offset += value;
    } else {
      break;
    }
  }
  return fallback;
}

inline std::vector<std::vector<unsigned char>> protobuf_messages_field(
    const std::vector<unsigned char> &input, unsigned wanted) {
  std::vector<std::vector<unsigned char>> result;
  size_t offset = 0;
  while (offset < input.size()) {
    uint64_t tag = 0, value = 0;
    if (!protobuf_read_varint(input, offset, tag))
      break;
    unsigned wire = tag & 7;
    if (wire == 0) {
      if (!protobuf_read_varint(input, offset, value))
        break;
    } else if (wire == 2) {
      if (!protobuf_read_varint(input, offset, value) ||
          value > input.size() - offset)
        break;
      if ((tag >> 3) == wanted)
        result.emplace_back(input.begin() + offset,
                            input.begin() + offset + value);
      offset += value;
    } else {
      break;
    }
  }
  return result;
}
