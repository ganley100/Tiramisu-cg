// tiramisu/src/host/game_versions.h
// Several versions of one game side by side: the current Steam release plus
// a legacy copy (e.g. ZOOM Platform's FlatOut: Ultimate Carnage, or its
// original Games for Windows Live release), an alpha or a beta. Each version stays its own Library tile; this header reads the
// version tag from the folder name so tiles say which is which, sort next to
// each other (current version first), and installing one never takes the
// other's folder. Pure (no Windows), gated by tests/test_game_versions.cpp.
#ifndef TIRAMISU_GAME_VERSIONS_H
#define TIRAMISU_GAME_VERSIONS_H

#include <cctype>
#include <functional>
#include <string>

namespace longan {

struct game_version {
  std::string base;  // the game's name without the tag ("FlatOut Ultimate Carnage")
  std::string tag;   // "Legacy", "Alpha", "Collector's Edition"... or "" (current)
  // 0 = the current release (no tag, or an edition tag such as Collector's
  // Edition); 1 = an older or pre-release build (legacy, alpha, beta, demo...)
  int age = 0;
};

namespace detail {

inline std::string lower(std::string s) {
  for (char& c : s) c = (char)std::tolower((unsigned char)c);
  return s;
}

// Folder-name words -> tag shown on the tile. Longest phrases first.
struct tag_rule { const char* words; const char* tag; int age; };
inline const tag_rule* tag_rules(int* n) {
  static const tag_rule k[] = {
      {"game of the year edition", "GOTY", 0},
      {"collectors edition", "Collector's Edition", 0},
      {"collector s edition", "Collector's Edition", 0},
      {"definitive edition", "Definitive Edition", 0},
      {"complete edition", "Complete Edition", 0},
      {"special edition", "Special Edition", 0},
      {"legacy edition", "Legacy", 1},
      {"legacy version", "Legacy", 1},
      {"original version", "Original", 1},
      {"early access", "Early Access", 1},
      {"games for windows live", "GFWL", 1},
      {"games for windows", "GFWL", 1},
      {"gfwl", "GFWL", 1},
      {"remastered", "Remastered", 0},
      {"goty", "GOTY", 0},
      {"legacy", "Legacy", 1},
      {"original", "Original", 1},
      {"classic", "Classic", 1},
      {"prototype", "Prototype", 1},
      {"preview", "Preview", 1},
      {"alpha", "Alpha", 1},
      {"beta", "Beta", 1},
      {"demo", "Demo", 1},
  };
  *n = (int)(sizeof(k) / sizeof(k[0]));
  return k;
}

// Words of `s`: letters and digits; everything else separates.
inline std::string words_of(const std::string& s) {
  std::string out;
  bool sep = true;
  for (char ch : s) {
    const unsigned char c = (unsigned char)ch;
    if (std::isalnum(c)) {
      out += (char)std::tolower(c);
      sep = false;
    } else if (!sep) {
      out += ' ';
      sep = true;
    }
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

// Trim trailing separators and an unclosed "(" / "[" / " - " from a name.
inline std::string trim_tail(std::string s) {
  while (!s.empty()) {
    const char c = s.back();
    if (c == ' ' || c == '-' || c == '_' || c == '(' || c == '[' || c == ':' || c == ',' ||
        c == '.')
      s.pop_back();
    else
      break;
  }
  return s;
}

}  // namespace detail

// Reads the version tag at the END of a folder name:
//   "FlatOut Ultimate Carnage (Legacy)"            -> base, "Legacy", age 1
//   "FlatOut Ultimate Carnage Collector's Edition" -> base, "Collector's Edition"
//   "Trials Evolution Gold Edition"                -> unchanged, no tag
// An optional version number after an alpha/beta tag is kept in the tag
// ("Alpha 0.3").
inline game_version parse_game_version(const std::string& name) {
  game_version v;
  v.base = name;
  // A Steam beta installed by the app: "Title (Steam beta legacy)", or
  // "Title Steam beta legacy" once the folder name lost its brackets.
  {
    const std::string low = detail::lower(name);
    // "Title (Steam build 1234567890)": an older build pinned by manifest
    const auto bat = low.rfind("steam build ");
    if (bat != std::string::npos && bat > 0) {
      std::string id = name.substr(bat + 12);
      while (!id.empty() && (id.back() == ')' || id.back() == ']' || id.back() == ' ')) id.pop_back();
      const std::string base = detail::trim_tail(name.substr(0, bat));
      if (!id.empty() && !base.empty() && id.find(' ') == std::string::npos) {
        v.base = base;
        v.tag = "Build " + id;
        v.age = 1;
        return v;
      }
    }
    // "Title (Steam language polish)": a regional version
    const auto lat = low.rfind("steam language ");
    if (lat != std::string::npos && lat > 0) {
      std::string l = name.substr(lat + 15);
      while (!l.empty() && (l.back() == ')' || l.back() == ']' || l.back() == ' ')) l.pop_back();
      const std::string base = detail::trim_tail(name.substr(0, lat));
      if (!l.empty() && !base.empty() && l.find(' ') == std::string::npos) {
        l[0] = (char)std::toupper((unsigned char)l[0]);
        v.base = base;
        v.tag = l;
        v.age = 0;
        return v;
      }
    }
    const auto at = low.rfind("steam beta ");
    if (at != std::string::npos && at > 0) {
      std::string br = name.substr(at + 11);
      while (!br.empty() && (br.back() == ')' || br.back() == ']' || br.back() == ' '))
        br.pop_back();
      const std::string base = detail::trim_tail(name.substr(0, at));
      if (!br.empty() && !base.empty() && br.find(' ') == std::string::npos) {
        v.base = base;
        v.tag = "Beta: " + br;
        v.age = 1;
        return v;
      }
    }
  }
  int n = 0;
  const detail::tag_rule* rules = detail::tag_rules(&n);
  // Map positions of the original name to its word string so the base keeps
  // its original spelling and punctuation.
  std::string w;
  w = detail::words_of(name);
  // Optional trailing version number ("alpha 0 3", "beta 2").
  std::string ver;
  {
    std::string t = w;
    std::string tail;
    while (!t.empty()) {
      const auto sp = t.rfind(' ');
      const std::string last = sp == std::string::npos ? t : t.substr(sp + 1);
      bool digits = !last.empty();
      for (char c : last) digits = digits && (std::isdigit((unsigned char)c) || c == 'v');
      if (!digits || last == "v") break;
      tail = last + (tail.empty() ? "" : "." + tail);
      t = sp == std::string::npos ? "" : t.substr(0, sp);
    }
    if (!tail.empty()) {
      for (int i = 0; i < n; ++i) {
        const std::string r = rules[i].words;
        if (rules[i].age == 1 && t.size() >= r.size() &&
            t.compare(t.size() - r.size(), r.size(), r) == 0) {
          w = t;
          ver = tail;
          break;
        }
      }
    }
  }
  for (int i = 0; i < n; ++i) {
    const std::string r = rules[i].words;
    if (w.size() <= r.size() || w.compare(w.size() - r.size(), r.size(), r) != 0 ||
        w[w.size() - r.size() - 1] != ' ')
      continue;
    // Cut the same number of words off the original name.
    int words = 1;
    for (char c : r) words += c == ' ';
    if (!ver.empty()) {
      for (char c : ver) words += c == '.';
      ++words;
    }
    std::string base = name;
    for (int k = 0; k < words && !base.empty(); ++k) {
      base = detail::trim_tail(base);
      // also drop a closing bracket around the tag
      while (!base.empty() && (base.back() == ')' || base.back() == ']')) base.pop_back();
      base = detail::trim_tail(base);
      while (!base.empty() && std::isalnum((unsigned char)base.back())) base.pop_back();
      // "Collector's": the apostrophe-s pair counts as part of one word
      if (!base.empty() && (base.back() == '\'' || base.back() == '\xE2')) {
        base.pop_back();
      }
    }
    base = detail::trim_tail(base);
    if (base.empty()) break;
    v.base = base;
    v.tag = rules[i].tag;
    if (!ver.empty()) v.tag += " " + ver;
    v.age = rules[i].age;
    break;
  }
  return v;
}

// Shelf order key so versions of one game sit together, current first.
inline std::string game_version_sort_key(const std::string& name) {
  const game_version v = parse_game_version(name);
  return detail::words_of(v.base) + "\x01" + (char)('0' + v.age) + detail::lower(v.tag);
}

// A free folder name for a new install: `wanted` when unused, else
// "wanted (2)", "wanted (3)"... - an install never lands in (or replaces)
// another version's folder.
inline std::string unique_install_name(const std::string& wanted,
                                       const std::function<bool(const std::string&)>& taken) {
  if (!taken(wanted)) return wanted;
  for (int i = 2; i < 100; ++i) {
    const std::string c = wanted + " (" + std::to_string(i) + ")";
    if (!taken(c)) return c;
  }
  return wanted + " (new)";
}

}  // namespace longan

#endif
