// tests/test_game_versions.cpp - gate for src/host/game_versions.h
#include "../src/host/game_versions.h"

#include <cstdio>
#include <set>

static int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { printf("  PASS %s\n", msg); } \
    else { printf("  FAIL %s\n", msg); ++g_fail; } \
} while (0)

using longan::parse_game_version;

static bool is(const char* name, const char* base, const char* tag, int age) {
  const auto v = parse_game_version(name);
  const bool ok = v.base == base && v.tag == tag && v.age == age;
  if (!ok) printf("    '%s' -> base '%s' tag '%s' age %d\n", name, v.base.c_str(), v.tag.c_str(), v.age);
  return ok;
}

int main() {
  printf("game versions test\n");
  CHECK(is("FlatOut Ultimate Carnage", "FlatOut Ultimate Carnage", "", 0),
        "no tag: the current version");
  CHECK(is("FlatOut Ultimate Carnage Collector's Edition", "FlatOut Ultimate Carnage",
           "Collector's Edition", 0), "Collector's Edition is a current edition");
  CHECK(is("FlatOut Ultimate Carnage Collectors Edition", "FlatOut Ultimate Carnage",
           "Collector's Edition", 0), "Collectors Edition without apostrophe");
  CHECK(is("FlatOut Ultimate Carnage (Legacy)", "FlatOut Ultimate Carnage", "Legacy", 1),
        "(Legacy) in brackets");
  CHECK(is("FlatOut Ultimate Carnage - Legacy", "FlatOut Ultimate Carnage", "Legacy", 1),
        "- Legacy");
  CHECK(is("FlatOut_Ultimate_Carnage_Legacy", "FlatOut_Ultimate_Carnage", "Legacy", 1),
        "underscores");
  CHECK(is("Trials Evolution Gold Edition", "Trials Evolution Gold Edition", "", 0),
        "Gold Edition is part of the title, not a tag");
  CHECK(is("Ford Racing Off Road Alpha 0.3", "Ford Racing Off Road", "Alpha 0.3", 1),
        "alpha with a version number");
  CHECK(is("FlatOut Ultimate Carnage GFWL", "FlatOut Ultimate Carnage", "GFWL", 1),
        "GFWL release is its own version");
  CHECK(is("FlatOut Ultimate Carnage (Games for Windows Live)", "FlatOut Ultimate Carnage",
           "GFWL", 1), "(Games for Windows Live)");
  CHECK(is("FlatOut Ultimate Carnage (Steam beta legacy)", "FlatOut Ultimate Carnage",
           "Beta: legacy", 1), "a Steam beta installed by the app");
  CHECK(is("FlatOut Ultimate Carnage Steam beta legacy", "FlatOut Ultimate Carnage",
           "Beta: legacy", 1), "the same folder after bracket removal");
  CHECK(is("Skater XL (Steam build 7123451234512345123)", "Skater XL", "Build 7123451234512345123", 1),
        "an old Steam build pinned by manifest");
  CHECK(is("Skater XL (Steam language polish)", "Skater XL", "Polish", 0),
        "a regional (language) version");
  CHECK(is("Some Game [Beta]", "Some Game", "Beta", 1), "[Beta]");
  CHECK(is("Alpha Protocol", "Alpha Protocol", "", 0), "a title starting with Alpha is not a tag");
  CHECK(is("Beta", "Beta", "", 0), "a title that is only a tag word stays a title");

  const std::string cur = longan::game_version_sort_key("FlatOut Ultimate Carnage Collector's Edition");
  const std::string leg = longan::game_version_sort_key("FlatOut Ultimate Carnage (Legacy)");
  const std::string other = longan::game_version_sort_key("FlatOut 2");
  CHECK(cur < leg, "current version sorts before the legacy one");
  CHECK(!(other > cur && other < leg), "another game does not sort between two versions");

  std::set<std::string> have = {"FlatOut Ultimate Carnage", "FlatOut Ultimate Carnage (2)"};
  auto taken = [&](const std::string& s) { return have.count(s) > 0; };
  CHECK(longan::unique_install_name("FlatOut Ultimate Carnage", taken) ==
            "FlatOut Ultimate Carnage (3)", "an install never takes an existing folder");
  CHECK(longan::unique_install_name("FlatOut 2", taken) == "FlatOut 2", "a free name is kept");

  printf("%s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
  return g_fail ? 1 : 0;
}
