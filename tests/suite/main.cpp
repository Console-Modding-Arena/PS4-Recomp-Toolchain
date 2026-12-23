// SPDX-License-Identifier: MIT
// The one hardware package: runs the C++23, platform and runtime tests in turn, each into its own
// log. A test that crashes the app is remembered: the next launch (no reinstall) marks it CRASHED,
// skips it and carries on. When every test has run, the next launch starts over.
//
// Progress: <test dir>/suite-progress.txt, one "start <name>" / "done <name> <rc>" line per event.
#include <cstdio>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include <unistd.h>

#include "../common/harness.h"

int cxx23_main();
int platform_main();
int runtime_main();

namespace {

struct Test {
  const char* name;
  int (*run)();
};
// runtime stays last: ReXGlue installs its SIGUSR1/SIGSEGV handlers on first use, replacing the
// ones the earlier tests set up, which is only safe once those tests are done.
constexpr Test kTests[] = {{"cxx23", cxx23_main}, {"platform", platform_main}, {"runtime", runtime_main}};

std::string progress_path() { return (harness::test_dir() / "suite-progress.txt").string(); }

void record(const std::string& line) {
  FILE* f = std::fopen(progress_path().c_str(), "a");
  if (!f) return;
  std::fprintf(f, "%s\n", line.c_str());
  std::fflush(f);
  fsync(fileno(f));
  std::fclose(f);
}

}  // namespace

int main() {
  // name -> "started" | "done <rc>" | "crashed"
  std::map<std::string, std::string> state;
  {
    std::ifstream in(progress_path());
    std::string verb, name, rc;
    for (std::string line; std::getline(in, line);) {
      verb = name = rc = "";
      auto a = line.find(' ');
      if (a == std::string::npos) continue;
      verb = line.substr(0, a);
      auto b = line.find(' ', a + 1);
      name = line.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
      if (b != std::string::npos) rc = line.substr(b + 1);
      if (verb == "start") state[name] = "started";
      else if (verb == "done") state[name] = "done " + rc;
      else if (verb == "crashed") state[name] = "crashed";
    }
  }
  bool all_finished = true;
  for (const auto& t : kTests) {
    auto it = state.find(t.name);
    if (it == state.end() || it->second == "started") all_finished = false;
  }
  if (all_finished) {  // a complete earlier round: start over
    std::remove(progress_path().c_str());
    state.clear();
  }

  std::vector<std::string> lines;
  for (const auto& t : kTests) {
    auto it = state.find(t.name);
    if (it != state.end() && it->second == "started") {
      record(std::string("crashed ") + t.name);
      state[t.name] = "crashed";
    }
    if (state.count(t.name)) continue;  // finished or crashed in an earlier launch
    record(std::string("start ") + t.name);
    const int rc = t.run();
    record(std::string("done ") + t.name + " " + std::to_string(rc));
    state[t.name] = "done " + std::to_string(rc);
  }

  harness::open("suite", "ps4-recomp hardware suite");
  int clean = 0;
  for (const auto& t : kTests) {
    const std::string& s = state[t.name];
    harness::emit(std::string(s == "done 0" ? "CLEAN " : s == "crashed" ? "CRASHED " : "FAILURES ") + t.name +
                  " (" + s + ", log " + t.name + ".txt)");
    clean += s == "done 0";
  }
  const std::string summary = std::to_string(clean) + " of 3 tests clean";
  harness::emit("DONE suite: " + summary);
  harness::notify("Recomp hardware suite: " + summary + " (logs in " + harness::test_dir().string() + ")");
#if defined(__ORBIS__)
  for (;;) sleep(1);
#else
  return clean == 3 ? 0 : 1;
#endif
}
