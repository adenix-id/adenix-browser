#include "qr_generator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace adenix {
namespace {

struct QrVersionSpec {
  int version;
  int totalCodewords;
  int ecPerBlock;
  int g1Blocks;
  int g1Data;
  int g2Blocks;
  int g2Data;
};

constexpr QrVersionSpec kQrSpecs[] = {
    {1, 26, 7, 1, 19, 0, 0},    {2, 44, 10, 1, 34, 0, 0},
    {3, 70, 15, 1, 55, 0, 0},   {4, 100, 20, 1, 80, 0, 0},
    {5, 134, 26, 1, 108, 0, 0}, {6, 172, 18, 2, 68, 0, 0},
    {7, 196, 20, 2, 78, 0, 0},  {8, 242, 24, 2, 97, 0, 0},
    {9, 292, 30, 2, 116, 0, 0}, {10, 346, 18, 2, 68, 2, 69},
    {11, 404, 20, 4, 81, 0, 0}, {12, 466, 24, 2, 92, 2, 93},
};

uint8_t GfMultiply(uint8_t x, uint8_t y) {
  int r = 0;
  for (int i = 7; i >= 0; --i) {
    r = (r << 1) ^ ((r >> 7) * 0x11D);
    r ^= ((y >> i) & 1) * x;
  }
  return static_cast<uint8_t>(r & 0xFF);
}

std::vector<uint8_t> ComputeRsDivisor(int degree) {
  std::vector<uint8_t> result(static_cast<size_t>(degree), 0);
  result.back() = 1;
  uint8_t root = 1;
  for (int i = 0; i < degree; ++i) {
    for (int j = 0; j < degree; ++j) {
      result[j] = GfMultiply(result[j], root);
      if (j + 1 < degree) {
        result[j] ^= result[j + 1];
      }
    }
    root = GfMultiply(root, 0x02);
  }
  return result;
}

std::vector<uint8_t> ComputeRsRemainder(const std::vector<uint8_t> &data,
                                        const std::vector<uint8_t> &divisor) {
  std::vector<uint8_t> result(divisor.size(), 0);
  for (uint8_t b : data) {
    uint8_t factor = b ^ result[0];
    std::rotate(result.begin(), result.begin() + 1, result.end());
    result.back() = 0;
    for (size_t i = 0; i < divisor.size(); ++i) {
      result[i] ^= GfMultiply(divisor[i], factor);
    }
  }
  return result;
}

void AppendBits(std::vector<uint8_t> &bits, uint32_t val, int len) {
  for (int i = len - 1; i >= 0; --i) {
    bits.push_back(static_cast<uint8_t>((val >> i) & 1));
  }
}

std::vector<int> GetAlignmentPositions(int version) {
  if (version <= 1)
    return {};
  int numAlign = version / 7 + 2;
  int size = version * 4 + 17;
  int step = (version == 32) ? 26
                             : ((size - 13) / (numAlign - 1) + 1) / 2 * 2;
  std::vector<int> res = {6};
  for (int pos = size - 7; static_cast<int>(res.size()) < numAlign;
       pos -= step) {
    res.insert(res.begin() + 1, pos);
  }
  return res;
}

void SetFunctionModule(std::vector<uint8_t> &modules,
                       std::vector<uint8_t> &isFunction, int size, int x, int y,
                       bool dark) {
  if (x < 0 || y < 0 || x >= size || y >= size)
    return;
  size_t idx = static_cast<size_t>(y * size + x);
  modules[idx] = dark ? 1 : 0;
  isFunction[idx] = 1;
}

void DrawFinderPattern(std::vector<uint8_t> &modules,
                       std::vector<uint8_t> &isFunction, int size, int cx,
                       int cy) {
  for (int dy = -4; dy <= 4; ++dy) {
    for (int dx = -4; dx <= 4; ++dx) {
      int dist = (std::max)(std::abs(dx), std::abs(dy));
      int x = cx + dx;
      int y = cy + dy;
      if (x >= 0 && y >= 0 && x < size && y < size) {
        SetFunctionModule(modules, isFunction, size, x, y,
                          dist != 2 && dist != 4);
      }
    }
  }
}

void DrawAlignmentPattern(std::vector<uint8_t> &modules,
                          std::vector<uint8_t> &isFunction, int size, int cx,
                          int cy) {
  for (int dy = -2; dy <= 2; ++dy) {
    for (int dx = -2; dx <= 2; ++dx) {
      int dist = (std::max)(std::abs(dx), std::abs(dy));
      SetFunctionModule(modules, isFunction, size, cx + dx, cy + dy,
                        dist != 1);
    }
  }
}

void DrawFormatBits(std::vector<uint8_t> &modules,
                    std::vector<uint8_t> &isFunction, int size, int mask) {
  // ECC Level L (bits 01)
  int data = (1 << 3) | mask;
  int rem = data;
  for (int i = 0; i < 10; ++i) {
    rem = (rem << 1) ^ (((rem >> 9) & 1) * 0x537);
  }
  int bits = ((data << 10) | rem) ^ 0x5412;

  for (int i = 0; i <= 5; ++i)
    SetFunctionModule(modules, isFunction, size, 8, i, ((bits >> i) & 1) != 0);
  SetFunctionModule(modules, isFunction, size, 8, 7, ((bits >> 6) & 1) != 0);
  SetFunctionModule(modules, isFunction, size, 8, 8, ((bits >> 7) & 1) != 0);
  SetFunctionModule(modules, isFunction, size, 7, 8, ((bits >> 8) & 1) != 0);
  for (int i = 9; i < 15; ++i)
    SetFunctionModule(modules, isFunction, size, 14 - i, 8,
                      ((bits >> i) & 1) != 0);

  for (int i = 0; i < 8; ++i)
    SetFunctionModule(modules, isFunction, size, size - 1 - i, 8,
                      ((bits >> i) & 1) != 0);
  for (int i = 8; i < 15; ++i)
    SetFunctionModule(modules, isFunction, size, 8, size - 15 + i,
                      ((bits >> i) & 1) != 0);
  SetFunctionModule(modules, isFunction, size, 8, size - 8, true);
}

void DrawVersionBits(std::vector<uint8_t> &modules,
                     std::vector<uint8_t> &isFunction, int size, int version) {
  if (version < 7)
    return;
  int rem = version;
  for (int i = 0; i < 12; ++i) {
    rem = (rem << 1) ^ (((rem >> 11) & 1) * 0x1F25);
  }
  int bits = (version << 12) | rem;
  for (int i = 0; i < 18; ++i) {
    bool bit = ((bits >> i) & 1) != 0;
    int a = size - 11 + (i % 3);
    int b = i / 3;
    SetFunctionModule(modules, isFunction, size, a, b, bit);
    SetFunctionModule(modules, isFunction, size, b, a, bit);
  }
}

void ApplyMask(std::vector<uint8_t> &modules,
               const std::vector<uint8_t> &isFunction, int size, int mask) {
  for (int y = 0; y < size; ++y) {
    for (int x = 0; x < size; ++x) {
      size_t idx = static_cast<size_t>(y * size + x);
      if (isFunction[idx])
        continue;
      bool invert = false;
      switch (mask) {
      case 0:
        invert = ((x + y) % 2) == 0;
        break;
      case 1:
        invert = (y % 2) == 0;
        break;
      case 2:
        invert = (x % 3) == 0;
        break;
      case 3:
        invert = ((x + y) % 3) == 0;
        break;
      case 4:
        invert = ((x / 3 + y / 2) % 2) == 0;
        break;
      case 5:
        invert = ((x * y) % 2 + (x * y) % 3) == 0;
        break;
      case 6:
        invert = (((x * y) % 2 + (x * y) % 3) % 2) == 0;
        break;
      case 7:
        invert = (((x + y) % 2 + (x * y) % 3) % 2) == 0;
        break;
      }
      if (invert) {
        modules[idx] ^= 1;
      }
    }
  }
}

int ScorePenalty(const std::vector<uint8_t> &modules, int size) {
  int penalty = 0;
  // Rule 1 & 3 (rows & cols)
  auto evalRun = [&](bool horizontal) {
    for (int i = 0; i < size; ++i) {
      int runColor = -1;
      int runLen = 0;
      std::array<int, 7> hist = {};
      int histLen = 0;
      auto pushRun = [&](int len) {
        if (histLen < 7) {
          hist[histLen++] = len;
        } else {
          std::rotate(hist.begin(), hist.begin() + 1, hist.end());
          hist[6] = len;
        }
      };
      for (int j = 0; j < size; ++j) {
        int val = horizontal ? modules[static_cast<size_t>(i * size + j)]
                             : modules[static_cast<size_t>(j * size + i)];
        if (val == runColor) {
          ++runLen;
          if (runLen == 5)
            penalty += 3;
          else if (runLen > 5)
            penalty += 1;
        } else {
          if (runColor != -1) {
            pushRun(runLen);
            if (runColor == 0 && histLen >= 5) {
              // Rough finder-like pattern penalty check
              int u = hist[histLen - 5];
              if (u > 0 && hist[histLen - 4] == u &&
                  hist[histLen - 3] == 3 * u && hist[histLen - 2] == u &&
                  hist[histLen - 1] >= u * 4) {
                penalty += 40;
              }
            }
          }
          runColor = val;
          runLen = 1;
        }
      }
    }
  };
  evalRun(true);
  evalRun(false);

  // Rule 2: 2x2 blocks
  for (int y = 0; y < size - 1; ++y) {
    for (int x = 0; x < size - 1; ++x) {
      uint8_t c = modules[static_cast<size_t>(y * size + x)];
      if (c == modules[static_cast<size_t>(y * size + x + 1)] &&
          c == modules[static_cast<size_t>((y + 1) * size + x)] &&
          c == modules[static_cast<size_t>((y + 1) * size + x + 1)]) {
        penalty += 3;
      }
    }
  }

  // Rule 4: balance dark modules
  int dark = 0;
  for (uint8_t m : modules)
    dark += m;
  int total = size * size;
  int k = (std::abs(dark * 20 - total * 10)) / total;
  if (k > 0)
    penalty += k * 10;

  return penalty;
}

} // namespace

QrMatrix EncodeQrCodeUtf8(const std::string &utf8Text) {
  if (utf8Text.empty())
    return {};

  std::string payload = utf8Text;
  bool hasNonAscii = false;
  for (unsigned char ch : payload) {
    if (ch >= 0x80) {
      hasNonAscii = true;
      break;
    }
  }
  const int eciBits = hasNonAscii ? 12 : 0; // ECI mode (4) + UTF-8 assignment 26 (8)

  // Fail closed instead of silently truncating & encoding a corrupted/different URL
  const QrVersionSpec *chosen = nullptr;
  for (const auto &spec : kQrSpecs) {
    int totalData = spec.g1Blocks * spec.g1Data + spec.g2Blocks * spec.g2Data;
    int headerBits = eciBits + ((spec.version >= 10) ? 20 : 12);
    size_t neededBits = static_cast<size_t>(headerBits) + payload.size() * 8;
    if (neededBits <= static_cast<size_t>(totalData * 8)) {
      chosen = &spec;
      break;
    }
  }
  if (!chosen)
    return {};

  int totalData = chosen->g1Blocks * chosen->g1Data +
                  chosen->g2Blocks * chosen->g2Data;
  std::vector<uint8_t> bits;
  bits.reserve(static_cast<size_t>(totalData * 8));
  if (hasNonAscii) {
    AppendBits(bits, 0b0111, 4); // ECI mode indicator
    AppendBits(bits, 26, 8);     // ECI 26 = UTF-8
  }
  AppendBits(bits, 0b0100, 4); // Byte mode
  AppendBits(bits, static_cast<uint32_t>(payload.size()),
             (chosen->version >= 10) ? 16 : 8);
  for (unsigned char ch : payload) {
    AppendBits(bits, ch, 8);
  }
  int capacityBits = totalData * 8;
  int terminator = (std::min)(4, capacityBits - static_cast<int>(bits.size()));
  AppendBits(bits, 0, terminator);
  while ((bits.size() % 8) != 0)
    bits.push_back(0);

  std::vector<uint8_t> dataBytes;
  dataBytes.reserve(static_cast<size_t>(totalData));
  for (size_t i = 0; i < bits.size(); i += 8) {
    uint8_t byteVal = 0;
    for (int b = 0; b < 8; ++b) {
      byteVal = static_cast<uint8_t>((byteVal << 1) | bits[i + b]);
    }
    dataBytes.push_back(byteVal);
  }
  for (uint8_t pad = 0xEC; static_cast<int>(dataBytes.size()) < totalData;
       pad ^= (0xEC ^ 0x11)) {
    dataBytes.push_back(pad);
  }

  // Split blocks & compute RS ECC
  std::vector<std::vector<uint8_t>> dataBlocks;
  std::vector<std::vector<uint8_t>> ecBlocks;
  auto divisor = ComputeRsDivisor(chosen->ecPerBlock);
  size_t offset = 0;
  for (int i = 0; i < chosen->g1Blocks; ++i) {
    std::vector<uint8_t> blk(dataBytes.begin() + offset,
                             dataBytes.begin() + offset + chosen->g1Data);
    offset += chosen->g1Data;
    ecBlocks.push_back(ComputeRsRemainder(blk, divisor));
    dataBlocks.push_back(std::move(blk));
  }
  for (int i = 0; i < chosen->g2Blocks; ++i) {
    std::vector<uint8_t> blk(dataBytes.begin() + offset,
                             dataBytes.begin() + offset + chosen->g2Data);
    offset += chosen->g2Data;
    ecBlocks.push_back(ComputeRsRemainder(blk, divisor));
    dataBlocks.push_back(std::move(blk));
  }

  // Interleave data and EC codewords
  std::vector<uint8_t> allCodewords;
  allCodewords.reserve(static_cast<size_t>(chosen->totalCodewords));
  size_t maxDataLen = 0;
  for (const auto &b : dataBlocks)
    maxDataLen = (std::max)(maxDataLen, b.size());
  for (size_t i = 0; i < maxDataLen; ++i) {
    for (const auto &b : dataBlocks) {
      if (i < b.size())
        allCodewords.push_back(b[i]);
    }
  }
  for (int i = 0; i < chosen->ecPerBlock; ++i) {
    for (const auto &ec : ecBlocks) {
      allCodewords.push_back(ec[static_cast<size_t>(i)]);
    }
  }

  // Build QR Matrix function modules
  int size = chosen->version * 4 + 17;
  std::vector<uint8_t> baseModules(static_cast<size_t>(size * size), 0);
  std::vector<uint8_t> isFunction(static_cast<size_t>(size * size), 0);

  for (int i = 0; i < size; ++i) {
    SetFunctionModule(baseModules, isFunction, size, 6, i, (i % 2) == 0);
    SetFunctionModule(baseModules, isFunction, size, i, 6, (i % 2) == 0);
  }
  DrawFinderPattern(baseModules, isFunction, size, 3, 3);
  DrawFinderPattern(baseModules, isFunction, size, size - 4, 3);
  DrawFinderPattern(baseModules, isFunction, size, 3, size - 4);

  auto alignPos = GetAlignmentPositions(chosen->version);
  for (size_t i = 0; i < alignPos.size(); ++i) {
    for (size_t j = 0; j < alignPos.size(); ++j) {
      if ((i == 0 && j == 0) || (i == 0 && j == alignPos.size() - 1) ||
          (i == alignPos.size() - 1 && j == 0)) {
        continue;
      }
      DrawAlignmentPattern(baseModules, isFunction, size, alignPos[i],
                           alignPos[j]);
    }
  }

  DrawFormatBits(baseModules, isFunction, size, 0);
  DrawVersionBits(baseModules, isFunction, size, chosen->version);

  // Place data bits in zigzag
  size_t bitIdx = 0;
  size_t totalBits = allCodewords.size() * 8;
  for (int right = size - 1; right >= 1; right -= 2) {
    if (right == 6)
      right = 5;
    for (int vert = 0; vert < size; ++vert) {
      for (int j = 0; j < 2; ++j) {
        int x = right - j;
        bool upward = (((right + 1) & 2) == 0);
        int y = upward ? (size - 1 - vert) : vert;
        size_t idx = static_cast<size_t>(y * size + x);
        if (!isFunction[idx] && bitIdx < totalBits) {
          uint8_t b = (allCodewords[bitIdx / 8] >> (7 - (bitIdx % 8))) & 1;
          baseModules[idx] = b;
          ++bitIdx;
        }
      }
    }
  }

  // Pick optimal mask
  int bestMask = 0;
  int minPenalty = (std::numeric_limits<int>::max)();
  std::vector<uint8_t> bestModules;
  for (int m = 0; m < 8; ++m) {
    auto trial = baseModules;
    ApplyMask(trial, isFunction, size, m);
    DrawFormatBits(trial, isFunction, size, m);
    int p = ScorePenalty(trial, size);
    if (p < minPenalty) {
      minPenalty = p;
      bestMask = m;
      bestModules = std::move(trial);
    }
  }
  (void)bestMask;

  QrMatrix out;
  out.size = size;
  out.modules = std::move(bestModules);
  return out;
}

} // namespace adenix
