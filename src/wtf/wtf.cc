#include "wtf/wtf.h"

#include "wtf/threading.h"

namespace WTF {

const char* Version() {
  return "mini-wtf 0.1";
}

void Initialize() {
  internal::InitializeMainThread();
}

}  // namespace WTF
