// Headless checks of the agent docs: the root AGENTS.md budget, nested AGENTS.md budgets, link targets and the
// documentation map. No engine, no GPU: ctest runs this.
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {

  // The root file loads into every agent session, so its size is a cost paid on every request.
  constexpr std::size_t ROOT_MAX_BYTES = 16 * 1024;
  constexpr std::size_t ROOT_MAX_LINES = 200;
  constexpr std::size_t NESTED_MAX_BYTES = 8 * 1024;
  // The tests catalog lists every app's flags and every headless check, so it gets more room.
  constexpr std::size_t TESTS_MAX_BYTES = 12 * 1024;

  // Normalized, without a trailing separator, so paths found under it compare as repo-relative strings.
  const std::filesystem::path REPO_ROOT = std::filesystem::path { VKE_REPO_ROOT "/" }.lexically_normal().parent_path();

  int g_checks = 0;
  int g_failures = 0;

  void check(const bool condition,
             const std::string& name)
  {
    ++g_checks;

    if (!condition)
    {
      ++g_failures;
      std::cout << "FAIL: " << name << '\n';
    }
  }

  std::string repoPath(const std::filesystem::path& path)
  {
    return path.lexically_relative(REPO_ROOT).generic_string();
  }

  std::string fileText(const std::filesystem::path& path)
  {
    std::ifstream file(path, std::ios::binary);
    check(file.is_open(), "opens " + repoPath(path));

    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
  }

  bool isSkippedDirectory(const std::filesystem::path& path)
  {
    const auto name = path.filename().string();
    return name.starts_with(".") || name.starts_with("cmake-build") || name == "bin" || name == "_deps" ||
           repoPath(path) == "source/include";
  }

  std::vector<std::filesystem::path> nestedAgentsFiles()
  {
    std::vector<std::filesystem::path> files;

    for (const auto* top : { "source", "tests" })
    {
      auto it = std::filesystem::recursive_directory_iterator(
        REPO_ROOT / top, std::filesystem::directory_options::skip_permission_denied);

      for (; it != std::filesystem::recursive_directory_iterator(); ++it)
      {
        if (it->is_directory() && isSkippedDirectory(it->path()))
        {
          it.disable_recursion_pending();
          continue;
        }

        if (it->is_regular_file() && it->path().filename() == "AGENTS.md")
        {
          files.push_back(it->path());
        }
      }
    }

    return files;
  }

  std::vector<std::filesystem::path> designNotes()
  {
    std::vector<std::filesystem::path> notes;

    for (const auto& entry : std::filesystem::directory_iterator(REPO_ROOT / "docs" / "architecture"))
    {
      if (entry.path().extension() == ".md")
      {
        notes.push_back(entry.path());
      }
    }

    return notes;
  }

  // Relative markdown link targets, with any #anchor removed.
  std::vector<std::string> relativeLinkTargets(const std::string& text)
  {
    static const std::regex link(R"(\]\(([^)\s]+)\))");

    std::vector<std::string> targets;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), link); it != std::sregex_iterator(); ++it)
    {
      const auto target = (*it)[1].str();
      if (target.starts_with("http://") || target.starts_with("https://") || target.starts_with("mailto:") ||
          target.starts_with("#"))
      {
        continue;
      }

      targets.push_back(target.substr(0, target.find('#')));
    }

    return targets;
  }

  void checkLinksResolve(const std::filesystem::path& file)
  {
    for (const auto& target : relativeLinkTargets(fileText(file)))
    {
      check(std::filesystem::exists(file.parent_path() / target), repoPath(file) + " links to missing " + target);
    }
  }

  void checkLinkParsing()
  {
    const auto targets = relativeLinkTargets(
      "[a](docs/a.md#part) [b](https://example.com) [c](#local) [d](../d.md) [e](mailto:x@y.z)");

    check(targets == std::vector<std::string> { "docs/a.md", "../d.md" }, "link targets drop anchors and external links");
  }

  void checkRootBudget()
  {
    const auto text = fileText(REPO_ROOT / "AGENTS.md");

    check(text.size() <= ROOT_MAX_BYTES,
          "root AGENTS.md is " + std::to_string(text.size()) + " bytes; move detail into a folder's AGENTS.md or "
          "docs/architecture/");
    check(static_cast<std::size_t>(std::ranges::count(text, '\n')) <= ROOT_MAX_LINES, "root AGENTS.md line budget");
  }

  void checkNestedFiles(const std::vector<std::filesystem::path>& files)
  {
    check(!files.empty(), "nested AGENTS.md files are found");

    const auto rootTargets = relativeLinkTargets(fileText(REPO_ROOT / "AGENTS.md"));

    for (const auto& file : files)
    {
      const auto size = fileText(file).size();
      const std::size_t budget = repoPath(file) == "tests/AGENTS.md" ? TESTS_MAX_BYTES : NESTED_MAX_BYTES;

      check(size <= budget, repoPath(file) + " is " + std::to_string(size) + " bytes");
      check(std::ranges::find(rootTargets, repoPath(file)) != rootTargets.end(),
            repoPath(file) + " is not linked from AGENTS.md");
    }
  }

  void checkDesignNotes(const std::vector<std::filesystem::path>& notes)
  {
    check(!notes.empty(), "design notes are found");

    const auto rootTargets = relativeLinkTargets(fileText(REPO_ROOT / "AGENTS.md"));

    for (const auto& note : notes)
    {
      const auto expected = "docs/architecture/" + note.filename().string();
      check(std::ranges::find(rootTargets, expected) != rootTargets.end(), expected + " is not in the documentation map");
    }
  }

} // namespace

int main()
{
  checkLinkParsing();
  checkRootBudget();

  const auto nested = nestedAgentsFiles();
  const auto notes = designNotes();

  checkNestedFiles(nested);
  checkDesignNotes(notes);

  checkLinksResolve(REPO_ROOT / "AGENTS.md");
  for (const auto& file : nested)
  {
    checkLinksResolve(file);
  }
  for (const auto& note : notes)
  {
    checkLinksResolve(note);
  }

  std::cout << g_checks - g_failures << " of " << g_checks << " checks passed\n";

  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
