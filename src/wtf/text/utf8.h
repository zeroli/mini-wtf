// UTF-8 ⇄ UTF-16 / Latin-1 编解码（对应 Blink wtf/text/utf8.h）。
//
// 接口沿用 Blink（源自 Unicode 官方 ConvertUTF.c）的"双指针推进"风格：
//   调用方传入 *source_start / *target_start，函数推进它们，返回结果码。
//   这样调用方可以分块流式处理：目标缓冲区不够时（kTargetExhausted）扩容后继续。
//
// strict 参数：
//   true  —— 遇到非法输入立刻返回 kSourceIllegal（用于"能否精确转换"的判断）；
//   false —— 用 U+FFFD 替换非法片段并继续（用于展示文本，与浏览器解码行为一致）。
#ifndef WTF_TEXT_UTF8_H_
#define WTF_TEXT_UTF8_H_

#include <cstddef>

#include "wtf/text/wtf_uchar.h"

namespace WTF {
namespace unicode {

enum ConversionResult {
  kConversionOK,      // 全部转换完成
  kSourceExhausted,   // 源末尾是一个不完整的多字节序列
  kTargetExhausted,   // 目标缓冲区空间不足
  kSourceIllegal,     // 源中有非法序列（仅 strict 模式）
};

// Latin-1 → UTF-8：0x80..0xFF 每个变成 2 字节。不会出现非法输入。
ConversionResult ConvertLatin1ToUTF8(const LChar** source_start, const LChar* source_end,
                                     char** target_start, char* target_end);

// UTF-16 → UTF-8。孤立代理在 strict 模式下非法，否则编码为 U+FFFD。
ConversionResult ConvertUTF16ToUTF8(const UChar** source_start, const UChar* source_end,
                                    char** target_start, char* target_end, bool strict = true);

// UTF-8 → UTF-16。拒绝：过长编码（overlong，如 C0 80 表示 NUL）、编码了代理区的序列、
// 超过 U+10FFFF 的码点、非法的首字节/续字节。
// is_source_all_ascii（可选）输出源是否纯 ASCII，调用方可借此改为构造 8 位字符串。
ConversionResult ConvertUTF8ToUTF16(const char** source_start, const char* source_end,
                                    UChar** target_start, UChar* target_end,
                                    bool* is_source_all_ascii = nullptr, bool strict = true);

// 不做实际转换，直接从 UTF-8 计算"转换后 UTF-16 字符串"的哈希（高 8 位清零）与长度。
// AtomicString 用它在表里查找 UTF-8 字面量，命中时完全省去分配与转码。
// 输入非法时返回 0（合法字符串的哈希永不为 0）。
unsigned CalculateStringHashAndLengthFromUTF8MaskingTop8Bits(const char* data,
                                                             const char* data_end,
                                                             unsigned& data_length,
                                                             unsigned& utf16_length);

// 判断 UTF-16 串 a 与 UTF-8 串 b 是否表示同一字符串（同样不做分配）。
bool EqualUTF16WithUTF8(const UChar* a, const UChar* a_end, const char* b, const char* b_end);
bool EqualLatin1WithUTF8(const LChar* a, const LChar* a_end, const char* b, const char* b_end);

}  // namespace unicode
}  // namespace WTF

#endif  // WTF_TEXT_UTF8_H_
