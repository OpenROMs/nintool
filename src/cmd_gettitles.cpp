#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>

#include "nintool/cli.h"
#include "nintool/common.h"
#include "nintool/disc.h"

namespace fs = std::filesystem;

namespace nintool {
namespace {

constexpr const char* kTitlesUrl = "https://www.gametdb.com/wiitdb.txt";

std::string upper(std::string s) {
  for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

std::string trim(const std::string& s) {
  size_t begin = 0;
  while (begin < s.size() && std::isspace(static_cast<unsigned char>(s[begin]))) ++begin;
  size_t end = s.size();
  while (end > begin && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
  return s.substr(begin, end - begin);
}

std::string default_db_path() {
  const char* home = std::getenv("HOME");
  if (home == nullptr || *home == '\0') home = std::getenv("USERPROFILE");
  if (home == nullptr || *home == '\0') return "wiitdb.txt";
  return (fs::path(home) / ".nintool" / "wiitdb.txt").string();
}

bool looks_like_id(const std::string& s) {
  if (s.size() < 4 || s.size() > 6) return false;
  for (char c : s) {
    if (!std::isalnum(static_cast<unsigned char>(c))) return false;
  }
  return true;
}

std::string shell_quote(const std::string& value) {
#ifdef _WIN32
  std::string out = "\"";
  for (char c : value) {
    if (c == '"') out += "\\\"";
    else out += c;
  }
  return out + "\"";
#else
  std::string out = "'";
  for (char c : value) {
    if (c == '\'') out += "'\\''";
    else out += c;
  }
  return out + "'";
#endif
}

bool download_titles(const std::string& destination) {
  const fs::path path(destination);
  if (path.has_parent_path()) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
  }
  const std::string command = "curl -fsSL --max-time 120 -o " + shell_quote(destination) +
                              " " + shell_quote(kTitlesUrl);
  return std::system(command.c_str()) == 0 && fs::exists(path);
}

std::map<std::string, std::string> load_titles(const std::string& path) {
  std::ifstream in{fs::path(path)};
  if (!in) {
    fail("cannot read title database '" + path +
         "'; pass --db PATH or --download to fetch it");
  }
  std::map<std::string, std::string> titles;
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    line = trim(line);
    if (line.empty() || line[0] == '#') continue;
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = trim(line.substr(0, eq));
    const std::string title = trim(line.substr(eq + 1));
    if (key.empty() || key == "TITLES") continue;
    titles[upper(key)] = title;
  }
  return titles;
}

}  // namespace

CLI::App* make_gettitles_cmd(CLI::App& parent, GetTitlesOptions& opts) {
  CLI::App* cmd = parent.add_subcommand("gettitles", "Look up a disc title from a wiitdb database");
  cmd->add_option("image", opts.input, "Disc image or 6-character game ID");
  cmd->add_option("-i,--input", opts.input, "Disc image or 6-character game ID");
  cmd->add_option("--db", opts.db, "wiitdb.txt path (default ~/.nintool/wiitdb.txt)");
  cmd->add_flag("--download", opts.download, "Download wiitdb.txt from GameTDB first");
  cmd->add_flag("-j,--json", opts.json, "Output as JSON");
  cmd->footer(
      "The database uses the public GameTDB wiitdb.txt format ('GAMEID = Title').\n"
      "--download shells out to curl and is skipped gracefully when it is unavailable.");
  return cmd;
}

int run_gettitles(const GetTitlesOptions& opts) {
  if (opts.input.empty()) fail("an image path or 6-character game ID is required");
  const std::string db_path = opts.db.empty() ? default_db_path() : opts.db;

  if (opts.download && !download_titles(db_path)) {
    if (fs::exists(fs::path(db_path))) {
      std::fprintf(stderr, "nintool: warning: title download failed; using '%s'\n",
                   db_path.c_str());
    } else {
      std::fprintf(stderr,
                   "nintool: warning: title download failed and '%s' does not exist\n",
                   db_path.c_str());
    }
  }

  std::string game_id;
  const bool is_existing_file = fs::exists(fs::path(opts.input));
  if (!is_existing_file && looks_like_id(opts.input)) {
    game_id = upper(opts.input);
  } else {
    Disc disc(opts.input);
    const NodDiscHeader header = disc.header();
    game_id = upper(trim_fixed(header.game_id, sizeof(header.game_id)));
  }

  const std::map<std::string, std::string> titles = load_titles(db_path);
  std::string title;
  auto it = titles.find(game_id);
  if (it != titles.end()) title = it->second;

  if (opts.json) {
    std::cout << "{\n";
    std::cout << "  \"game_id\": \"" << json_escape(game_id) << "\",\n";
    std::cout << "  \"title\": \"" << json_escape(title) << "\",\n";
    std::cout << "  \"found\": " << (title.empty() ? "false" : "true") << "\n";
    std::cout << "}\n";
  } else {
    std::printf("%s  %s\n", game_id.c_str(), title.empty() ? "(unknown title)" : title.c_str());
  }

  if (title.empty()) {
    std::fprintf(stderr, "nintool: no title for %s in '%s'\n", game_id.c_str(), db_path.c_str());
    return 1;
  }
  return 0;
}

}  // namespace nintool
