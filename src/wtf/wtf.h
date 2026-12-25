// mini-wtf 总入口。
//
// Blink 中 WTF::Initialize() 负责：记录主线程、初始化分区分配器、
// 创建主线程的 AtomicStringTable 等。随着后续步骤推进，这里会逐渐丰富。
#ifndef WTF_WTF_H_
#define WTF_WTF_H_

namespace WTF {

// 返回库版本字符串，用于验证链接正常。
const char* Version();

// 初始化 WTF：必须在主线程、在使用任何 WTF 设施之前调用一次。
void Initialize();

}  // namespace WTF

#endif  // WTF_WTF_H_
