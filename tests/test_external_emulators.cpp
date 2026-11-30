// tests/test_external_emulators.cpp - gate for src/host/external_emulators.h
#include "../src/host/external_emulators.h"

#include <cstdio>

static int g_fail = 0;
#define CHECK(cond, msg) do { if (cond) printf("  PASS %s\n", msg); \
  else { printf("  FAIL %s\n", msg); ++g_fail; } } while (0)

int main() {
  using namespace longan;
  printf("external emulators test\n");
  auto x = external_emulator_for("xbox", "D:\\Games\\Halo 2.iso", "", "");
  CHECK(x.uri == "xemu:?disc=D%3A%5CGames%5CHalo%202.iso", "xemu gets the encoded disc image");
  auto xf = external_emulator_for("xbox", "", "D:\\Games\\Halo", "default.xbe");
  CHECK(xf.uri.empty() && !xf.why_not.empty(), "xemu refuses an extracted folder");
  auto z = external_emulator_for("xbox360", "", "D:\\Games\\Forza 2", "default.xex");
  CHECK(z.uri == "gamevault-xenia:?cmd=%22D%3A%5CGames%5CForza%202%5Cdefault.xex%22",
        "Xenia gets the quoted, encoded default.xex");
  auto zi = external_emulator_for("xbox360", "E:\\Gears.iso", "", "");
  CHECK(zi.uri == "gamevault-xenia:?cmd=%22E%3A%5CGears.iso%22", "Xenia gets a disc image");
  CHECK(external_emulator_for("ps3", "a", "", "").uri.empty(), "other platforms: none");
  printf("%s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
  return g_fail;
}
