#include "wtf/text/utf8.h"

#include <cstdint>

#include "wtf/assertions.h"
#include "wtf/text/string_hasher.h"
#include "wtf/text/unicode.h"

namespace WTF {
namespace unicode {

namespace {

constexpr UChar32 kIllegal = -1;     // 非法序列
constexpr UChar32 kIncomplete = -2;  // 序列在输入末尾被截断

// 解码一个 UTF-8 码点，p 推进到已消费字节之后。
//
// 采用 WHATWG Encoding 标准的解码算法：根据首字节确定后续字节数，并收窄"第二个字节"的
// 合法范围，从而在一个地方同时拒绝三类非法输入：
//   E0 后必须是 A0..BF —— 否则是过长编码（overlong），本可以用 2 字节表示；
//   ED 后必须是 80..9F —— 否则编码的是 U+D800..U+DFFF 代理区；
//   F0 后必须是 90..BF —— 否则是过长编码；
//   F4 后必须是 80..8F —— 否则超过 U+10FFFF。
// C0、C1（必然过长）以及 F5..FF 作为首字节直接非法。
// 出错时不消费那个"不合格"的字节，这就是 Unicode 推荐的"最大子部分"替换策略：
// 一个坏序列只产生一个 U+FFFD，且不会吞掉后面合法字符的首字节。
UChar32 DecodeOne(const uint8_t*& p, const uint8_t* end) {
  uint8_t lead = *p++;
  if (lead < 0x80)
    return lead;

  int needed;
  UChar32 code_point;
  uint8_t lower = 0x80;
  uint8_t upper = 0xBF;
  if (lead >= 0xC2 && lead <= 0xDF) {
    needed = 1;
    code_point = lead & 0x1F;
  } else if (lead >= 0xE0 && lead <= 0xEF) {
    if (lead == 0xE0)
      lower = 0xA0;
    if (lead == 0xED)
      upper = 0x9F;
    needed = 2;
    code_point = lead & 0x0F;
  } else if (lead >= 0xF0 && lead <= 0xF4) {
    if (lead == 0xF0)
      lower = 0x90;
    if (lead == 0xF4)
      upper = 0x8F;
    needed = 3;
    code_point = lead & 0x07;
  } else {
    return kIllegal;
  }

  for (int i = 0; i < needed; ++i) {
    if (p == end)
      return kIncomplete;
    uint8_t byte = *p;
    if (byte < lower || byte > upper)
      return kIllegal;
    lower = 0x80;
    upper = 0xBF;
    code_point = (code_point << 6) | (byte & 0x3F);
    ++p;
  }
  return code_point;
}

// 把码点写成 UTF-8；空间不足返回 false 且不写任何字节。
bool EncodeOne(UChar32 c, char*& target, char* target_end) {
  int length = UTF8Length(c);
  if (target_end - target < length)
    return false;
  auto* out = reinterpret_cast<uint8_t*>(target);
  switch (length) {
    case 1:
      out[0] = static_cast<uint8_t>(c);
      break;
    case 2:
      out[0] = static_cast<uint8_t>(0xC0 | (c >> 6));
      out[1] = static_cast<uint8_t>(0x80 | (c & 0x3F));
      break;
    case 3:
      out[0] = static_cast<uint8_t>(0xE0 | (c >> 12));
      out[1] = static_cast<uint8_t>(0x80 | ((c >> 6) & 0x3F));
      out[2] = static_cast<uint8_t>(0x80 | (c & 0x3F));
      break;
    default:
      out[0] = static_cast<uint8_t>(0xF0 | (c >> 18));
      out[1] = static_cast<uint8_t>(0x80 | ((c >> 12) & 0x3F));
      out[2] = static_cast<uint8_t>(0x80 | ((c >> 6) & 0x3F));
      out[3] = static_cast<uint8_t>(0x80 | (c & 0x3F));
      break;
  }
  target += length;
  return true;
}

}  // namespace

ConversionResult ConvertLatin1ToUTF8(const LChar** source_start, const LChar* source_end,
                                     char** target_start, char* target_end) {
  const LChar* source = *source_start;
  char* target = *target_start;
  ConversionResult result = kConversionOK;
  while (source < source_end) {
    if (!EncodeOne(*source, target, target_end)) {
      result = kTargetExhausted;
      break;
    }
    ++source;
  }
  *source_start = source;
  *target_start = target;
  return result;
}

ConversionResult ConvertUTF16ToUTF8(const UChar** source_start, const UChar* source_end,
                                    char** target_start, char* target_end, bool strict) {
  const UChar* source = *source_start;
  char* target = *target_start;
  ConversionResult result = kConversionOK;
  while (source < source_end) {
    const UChar* old_source = source;
    UChar32 c = *source++;
    if (IsLeadSurrogate(c)) {
      if (source < source_end && IsTrailSurrogate(*source)) {
        c = ToSupplementary(static_cast<UChar>(c), *source++);
      } else if (source == source_end && strict) {
        // 末尾只剩一个 lead：可能是被截断的流，回退让调用方补齐后重试。
        source = old_source;
        result = kSourceExhausted;
        break;
      } else if (strict) {
        source = old_source;
        result = kSourceIllegal;
        break;
      } else {
        c = kReplacementCharacter;
      }
    } else if (IsTrailSurrogate(c)) {
      if (strict) {
        source = old_source;
        result = kSourceIllegal;
        break;
      }
      c = kReplacementCharacter;
    }
    if (!EncodeOne(c, target, target_end)) {
      source = old_source;
      result = kTargetExhausted;
      break;
    }
  }
  *source_start = source;
  *target_start = target;
  return result;
}

ConversionResult ConvertUTF8ToUTF16(const char** source_start, const char* source_end,
                                    UChar** target_start, UChar* target_end,
                                    bool* is_source_all_ascii, bool strict) {
  auto* source = reinterpret_cast<const uint8_t*>(*source_start);
  auto* end = reinterpret_cast<const uint8_t*>(source_end);
  UChar* target = *target_start;
  uint8_t or_all_data = 0;
  ConversionResult result = kConversionOK;
  while (source < end) {
    const uint8_t* old_source = source;
    // ASCII 快路径：不进入解码函数。
    if (*source < 0x80) {
      if (target >= target_end) {
        result = kTargetExhausted;
        break;
      }
      *target++ = *source++;
      continue;
    }
    or_all_data |= 0x80;
    UChar32 c = DecodeOne(source, end);
    if (c == kIncomplete) {
      source = old_source;
      result = kSourceExhausted;
      break;
    }
    if (c == kIllegal) {
      if (strict) {
        source = old_source;
        result = kSourceIllegal;
        break;
      }
      c = kReplacementCharacter;
    }
    if (target_end - target < UTF16Length(c)) {
      source = old_source;
      result = kTargetExhausted;
      break;
    }
    if (IsBMP(c)) {
      *target++ = static_cast<UChar>(c);
    } else {
      *target++ = LeadSurrogate(c);
      *target++ = TrailSurrogate(c);
    }
  }
  *source_start = reinterpret_cast<const char*>(source);
  *target_start = target;
  if (is_source_all_ascii)
    *is_source_all_ascii = !(or_all_data & 0x80);
  return result;
}

unsigned CalculateStringHashAndLengthFromUTF8MaskingTop8Bits(const char* data,
                                                             const char* data_end,
                                                             unsigned& data_length,
                                                             unsigned& utf16_length) {
  auto* p = reinterpret_cast<const uint8_t*>(data);
  auto* end = reinterpret_cast<const uint8_t*>(data_end);
  StringHasher hasher;
  unsigned length = 0;
  while (p < end) {
    UChar32 c = DecodeOne(p, end);
    if (c < 0)
      return 0;
    if (IsBMP(c)) {
      hasher.AddCharacter(static_cast<UChar>(c));
      ++length;
    } else {
      hasher.AddCharacters(LeadSurrogate(c), TrailSurrogate(c));
      length += 2;
    }
  }
  data_length = static_cast<unsigned>(data_end - data);
  utf16_length = length;
  return hasher.HashWithTop8BitsMasked();
}

namespace {

// 逐码点比较：a 用 UTF-16 单元序列（LChar 视为码点 <= 0xFF），b 用 UTF-8。
template <typename CharType>
bool EqualWithUTF8(const CharType* a, const CharType* a_end, const char* b, const char* b_end) {
  auto* p = reinterpret_cast<const uint8_t*>(b);
  auto* end = reinterpret_cast<const uint8_t*>(b_end);
  while (p < end) {
    UChar32 c = DecodeOne(p, end);
    if (c < 0)
      return false;
    if (IsBMP(c)) {
      if (a == a_end || *a++ != c)
        return false;
    } else {
      if constexpr (sizeof(CharType) == 1) {
        return false;  // Latin-1 不可能包含补充平面字符
      } else {
        if (a_end - a < 2 || a[0] != LeadSurrogate(c) || a[1] != TrailSurrogate(c))
          return false;
        a += 2;
      }
    }
  }
  return a == a_end;
}

}  // namespace

bool EqualUTF16WithUTF8(const UChar* a, const UChar* a_end, const char* b, const char* b_end) {
  return EqualWithUTF8(a, a_end, b, b_end);
}

bool EqualLatin1WithUTF8(const LChar* a, const LChar* a_end, const char* b, const char* b_end) {
  return EqualWithUTF8(a, a_end, b, b_end);
}

}  // namespace unicode
}  // namespace WTF
