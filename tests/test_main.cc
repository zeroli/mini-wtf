#include "mini_test.h"
#include "wtf/wtf.h"

int main(int argc, char** argv) {
  WTF::Initialize();
  return mini_test::RunAllTests(argc, argv);
}
