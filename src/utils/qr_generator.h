#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace adenix {

struct QrMatrix {
  int size = 0;
  std::vector<uint8_t> modules; // 1 = dark, 0 = light

  bool IsValid() const {
    return size > 0 && modules.size() == static_cast<size_t>(size * size);
  }

  bool At(int x, int y) const {
    if (x < 0 || y < 0 || x >= size || y >= size)
      return false;
    return modules[static_cast<size_t>(y * size + x)] != 0;
  }
};

// Encodes UTF-8 string into an ISO/IEC 18004 QR Code matrix (Byte mode, ECC-L, V1..V12).
QrMatrix EncodeQrCodeUtf8(const std::string &utf8Text);

} // namespace adenix
