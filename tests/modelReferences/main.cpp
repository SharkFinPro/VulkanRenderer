// Headless checks of the files a model refers to by name: percent-encoded names, names that hold a literal '%' and
// names that would decode to a file outside the model's folder. Fixture files are written to a temp directory.
// No engine, no GPU: ctest runs this.
#include "source/components/assets/objects/ModelIOSystem.h"
#include "source/components/assets/objects/ModelImport.h"
#include "source/components/assets/objects/ModelReference.h"
#include <assimp/IOStream.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace {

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

  std::filesystem::path fromUtf8(const std::string& text)
  {
    return { std::u8string(text.begin(), text.end()) };
  }

  std::string toUtf8(const std::filesystem::path& path)
  {
    const std::u8string text = path.u8string();

    return { text.begin(), text.end() };
  }

  void writeFile(const std::filesystem::path& path,
                 const std::string& bytes)
  {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path, std::ios::binary);
    file << bytes;

    if (!file)
    {
      throw std::runtime_error("cannot write fixture " + toUtf8(path));
    }
  }

  // One triangle whose second corner is at x = width: three positions, then three 16 bit indices
  std::string triangle(const float width)
  {
    const float positions[9] { 0.0f, 0.0f, 0.0f, width, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
    constexpr uint16_t indices[4] { 0, 1, 2, 0 };

    std::string bytes(reinterpret_cast<const char*>(positions), sizeof(positions));
    bytes.append(reinterpret_cast<const char*>(indices), sizeof(indices));

    return bytes;
  }

  std::string gltf(const std::string& uri)
  {
    return std::string(R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)") +
           R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],)" +
           R"("buffers":[{"uri":")" + uri + R"(","byteLength":44}],)" +
           R"("bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],)" +
           R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],)" +
           R"("max":[9,1,0]},{"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}]})";
  }

  std::string gltf1(const std::string& uri)
  {
    return std::string(R"({"asset":{"version":"1.0"},"scene":"s","scenes":{"s":{"nodes":["n"]}},)") +
           R"("nodes":{"n":{"meshes":["m"]}},)" +
           R"("meshes":{"m":{"primitives":[{"attributes":{"POSITION":"p"},"indices":"i"}]}},)" +
           R"("buffers":{"b":{"uri":")" + uri + R"(","byteLength":44,"type":"arraybuffer"}},)" +
           R"("bufferViews":{"vp":{"buffer":"b","byteOffset":0,"byteLength":36},)" +
           R"("vi":{"buffer":"b","byteOffset":36,"byteLength":6}},)" +
           R"("accessors":{"p":{"bufferView":"vp","byteOffset":0,"componentType":5126,"count":3,"type":"VEC3"},)" +
           R"("i":{"bufferView":"vi","byteOffset":0,"componentType":5123,"count":3,"type":"SCALAR"}}})";
  }

  // A binary glTF with the positions and indices in a file of their own, and a binary chunk nothing uses
  std::string glb(const std::string& uri)
  {
    std::string json =
      std::string(R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)") +
      R"("meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],)" +
      R"("buffers":[{"byteLength":4},{"uri":")" + uri + R"(","byteLength":44}],)" +
      R"("bufferViews":[{"buffer":1,"byteLength":36},{"buffer":1,"byteOffset":36,"byteLength":6}],)" +
      R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],)" +
      R"("max":[9,1,0]},{"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"}]})";

    json.resize((json.size() + 3) / 4 * 4, ' ');

    std::string bytes = "glTF";
    const auto append = [&bytes](const uint32_t value) {
      bytes.append(reinterpret_cast<const char*>(&value), sizeof(value));
    };
    append(2);
    append(static_cast<uint32_t>(32 + json.size()));
    append(static_cast<uint32_t>(json.size()));
    append(0x4E4F534A);

    bytes += json;
    append(4);
    append(0x004E4942);
    append(0);

    return bytes;
  }

  // The second corner's x of the loaded triangle, 0 if the model fails to load
  float loadedWidth(const std::string& path)
  {
    try
    {
      const auto model = vke::importModel(path, glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
      float width = 0.0f;

      for (const auto& vertex : model.vertices)
      {
        width = vertex.pos.x > width ? vertex.pos.x : width;
      }

      return model.vertices.size() == 3 && model.indices.size() == 3 ? width : 0.0f;
    }
    catch (const std::runtime_error& e)
    {
      std::cout << "  (threw: " << e.what() << ")\n";

      return 0.0f;
    }
  }

  bool isWidth(const float loaded,
               const float width)
  {
    return std::abs(loaded - width) < 0.5f;
  }

  bool loadsAs(const std::filesystem::path& model,
               const std::string& text,
               const float width)
  {
    writeFile(model, text);

    return isWidth(loadedWidth(toUtf8(model)), width);
  }

  bool fails(const std::filesystem::path& model,
             const std::string& text)
  {
    writeFile(model, text);

    return loadedWidth(toUtf8(model)) == 0.0f;
  }

  void checkNames()
  {
    const auto decodes = [](const std::string_view reference, const std::string_view expected) {
      const auto decoded = vke::decodeModelReference(reference);
      check(decoded && *decoded == expected, "decodes: " + std::string(reference));
    };
    const auto refused = [](const std::string_view reference) {
      check(!vke::decodeModelReference(reference), "has no decoded name: " + std::string(reference));
    };

    decodes("a%20b.bin", "a b.bin");
    decodes("a%2Fb%2fc%5Cd", "a/b/c\\d");
    decodes("%2541", "%41");
    decodes("%zz%20%4", "%zz %4");
    decodes("%20%", " %");
    decodes("%+1%20", "%+1 ");
    decodes("%C3%A9", "\xC3\xA9");
    decodes("a/%2e%2e/b", "a/../b");
    decodes("a//./%2e%2e", "a//./..");
    decodes("name.%20", "name. ");

    for (const char* reference : { "", "plain.bin", "%zz", "100%", "%2", "%00", "a%00b", "%ff.bin", "%C3",
                                   "%C0%AF", "%ED%A0%80", "%2Fetc", "%5Cshare", "/a%20b", "\\a%20b", "C%3A%5Cx",
                                   "c:a%20b", "file%3Ax", "a%3Astream", "%2e%2e", "%2e%2e/x", "a/%2e%2e/%2e%2e/x",
                                   "..%5cx", "%2e%2e%20/x", "%2e%2e./x", "%2e%20/x", "%20/x" })
    {
      refused(reference);
    }
  }

  void checkEncodedNames(const std::filesystem::path& root)
  {
    const auto folder = root / "encoded";
    const auto model = folder / "model.gltf";
    writeFile(folder / "my buffers" / "crate data.bin", triangle(2.0f));
    writeFile(folder / "plain.bin", triangle(3.0f));
    writeFile(folder / fromUtf8("caisse \xC3\xA9.bin"), triangle(4.0f));

    check(loadsAs(model, gltf("my%20buffers/crate%20data.bin"), 2.0f), "encoded space in folder and file loads");
    check(loadsAs(model, gltf("my%20buffers%2Fcrate%20data.bin"), 2.0f), "encoded separator inside the folder loads");
    check(loadsAs(model, gltf("plain.bin"), 3.0f), "unencoded name loads");
    check(loadsAs(model, gltf("caisse%20%C3%A9.bin"), 4.0f), "encoded non-ASCII name loads");
    check(loadsAs(model, gltf("caisse%20\xC3\xA9.bin"), 4.0f), "non-ASCII name beside an escape loads");
  }

  void checkLiteralPercent(const std::filesystem::path& root)
  {
    const auto folder = root / "literal";
    const auto model = folder / "model.gltf";
    writeFile(folder / "a%20b.bin", triangle(2.0f));
    writeFile(folder / "a b.bin", triangle(3.0f));
    writeFile(folder / "c d.bin", triangle(4.0f));
    writeFile(folder / "bad%zz.bin", triangle(5.0f));
    writeFile(folder / "bad %zz %4.bin", triangle(6.0f));
    writeFile(folder / "end %", triangle(7.0f));
    writeFile(folder / "%41.bin", triangle(8.0f));
    writeFile(folder / "B.bin", triangle(9.0f));

    check(loadsAs(model, gltf("a%20b.bin"), 2.0f), "a file with a literal % wins over the decoded name");
    check(loadsAs(model, gltf("c%20d.bin"), 4.0f), "without that file the decoded name loads");
    check(loadsAs(model, gltf("bad%zz.bin"), 5.0f), "malformed escape opens as written");
    check(loadsAs(model, gltf("bad%20%zz%20%4.bin"), 6.0f), "malformed escapes stay beside decoded ones");
    check(loadsAs(model, gltf("end%20%"), 7.0f), "trailing % stays");
    check(loadsAs(model, gltf("%2541.bin"), 8.0f), "a name is decoded once");
    check(fails(model, gltf("%2542.bin")), "a name is not decoded twice");
    check(fails(model, gltf("B.bin%00")), "embedded NUL is refused");
    check(fails(model, gltf("absent%20file.bin")), "a file missing under both names fails");
  }

  // The model is in root/escape/model, so root/escape/outside.bin is outside its folder
  void checkEscapes(const std::filesystem::path& root)
  {
    const auto outside = root / "escape" / "outside.bin";
    const auto folder = root / "escape" / "model";
    const auto model = folder / "model.gltf";
    writeFile(outside, triangle(2.0f));
    writeFile(folder / "inside.bin", triangle(3.0f));
    std::filesystem::create_directories(folder / "sub");

    check(loadsAs(model, gltf("../outside.bin"), 2.0f), "control: the outside file is a good buffer");
    check(loadsAs(model, gltf("sub/%2e%2e/inside.bin"), 3.0f), "control: .. that stays inside loads");
    check(loadsAs(model, gltf("sub%2F..%2Finside.bin"), 3.0f), "control: encoded separators inside load");

    for (const char* uri : { "%2e%2e/outside.bin", "..%2foutside.bin", "..%5coutside.bin", "%2E%2E%5Coutside.bin",
                             "sub/%2e%2e/%2e%2e/outside.bin", "%2e/%2e%2e/outside.bin", "..%20/outside%2Ebin",
                             "%2e%2e%2e/outside.bin", "%2e%2e%20/outside.bin", "sub/.%20/%2e%2e/%2e%2e/outside.bin" })
    {
      check(fails(model, gltf(uri)), std::string("climbing out is refused: ") + uri);
    }

    // An absolute path, its separators and colon encoded
    std::string absolute;

    for (const char c : outside.generic_string())
    {
      absolute += c == '/' ? std::string("%2F") : c == ':' ? std::string("%3A") : std::string(1, c);
    }

    check(fails(model, gltf(absolute)), "encoded absolute path is refused: " + absolute);
  }

  bool linkDirectory(const std::filesystem::path& target,
                     const std::filesystem::path& link)
  {
    std::error_code error;
    std::filesystem::create_directory_symlink(target, link, error);

#ifdef _WIN32
    // Symlinks need a privilege on Windows, junctions do not
    if (error)
    {
      const std::string command =
        "mklink /J \"" + link.string() + "\" \"" + target.string() + "\" >nul";

      return std::system(command.c_str()) == 0;
    }
#endif

    return std::filesystem::is_directory(link, error);
  }

  void checkLinks(const std::filesystem::path& root)
  {
    const auto outside = root / "linked" / "outside";
    const auto folder = root / "linked" / "model";
    const auto model = folder / "model.gltf";
    writeFile(outside / "far away.bin", triangle(2.0f));
    writeFile(folder / "real" / "near by.bin", triangle(3.0f));

    if (!linkDirectory(outside, folder / "out") || !linkDirectory(folder / "real", folder / "in"))
    {
      std::cout << "SKIPPED: cannot link directories here\n";
      return;
    }

    check(loadsAs(model, gltf("out/far away.bin"), 2.0f), "control: the link leads to a good buffer");
    check(loadsAs(model, gltf("in/near%20by.bin"), 3.0f), "a link that stays inside is followed");
    check(fails(model, gltf("out/far%20away.bin")), "a link leading outside is refused");

    // Removed here, so that nothing recurses through them
    std::filesystem::remove(folder / "out");
    std::filesystem::remove(folder / "in");
  }

  void checkModelPath(const std::filesystem::path& root)
  {
    const auto folder = root / fromUtf8("mod\xC3\xA8les%20x");
    writeFile(folder / "crate data.bin", triangle(2.0f));

    check(loadsAs(folder / "model.gltf", gltf("crate%20data.bin"), 2.0f), "the model's folder is not decoded");
    check(isWidth(loadedWidth(toUtf8(folder) + "/model.gltf"), 2.0f), "a path with a forward slash before the name");

    writeFile(folder / "my model.gltf", gltf("crate%20data.bin"));
    check(loadedWidth(toUtf8(folder / "my%20model.gltf")) == 0.0f, "the model's own name is not decoded");

    const auto previous = std::filesystem::current_path();
    std::filesystem::current_path(folder);
    const float bare = loadedWidth("model.gltf");
    std::filesystem::current_path(previous);
    check(isWidth(bare, 2.0f), "a model path without a folder");
  }

  // The handler itself: Assimp may ask whether a file exists or just open it, so the two have to agree
  void checkHandler(const std::filesystem::path& root)
  {
    const auto folder = root / "handler" / "model";
    writeFile(folder / "crate data.bin", triangle(2.0f));
    writeFile(root / "handler" / "outside.bin", triangle(2.0f));

    const std::string prefix = toUtf8(folder) + "/";
    vke::ModelIOSystem files(prefix + "model.gltf");

    const auto opens = [&files, &prefix](const std::string& reference, const bool expected) {
      const std::string name = prefix + reference;
      Assimp::IOStream* stream = files.Open(name.c_str(), "rb");
      check(files.Exists(name.c_str()) == expected && (stream != nullptr) == expected,
            "Exists and Open agree: " + reference);

      if (stream)
      {
        files.Close(stream);
      }
    };

    opens("crate%20data.bin", true);
    opens("crate data.bin", true);
    opens("absent%20file.bin", false);
    opens("%2e%2e/outside.bin", false);

    check(files.Open((prefix + "new.bin").c_str(), "wb") == nullptr && !std::filesystem::exists(folder / "new.bin"),
          "nothing is opened for writing");
  }

  void checkOtherFormats(const std::filesystem::path& root)
  {
    const auto folder = root / "formats";
    writeFile(folder / "crate data.bin", triangle(2.0f));

    check(loadsAs(folder / "old.gltf", gltf1("crate%20data.bin"), 2.0f), "glTF 1 buffer with an encoded name");
    check(loadsAs(folder / "model.glb", glb("crate%20data.bin"), 2.0f), "glb with an external buffer");
  }

} // namespace

int main()
{
  const auto root = std::filesystem::temp_directory_path() /
    ("vke_modelReferences_" + std::to_string(std::random_device {}()));
  std::filesystem::create_directories(root);

  try
  {
    checkNames();
    checkEncodedNames(root);
    checkLiteralPercent(root);
    checkEscapes(root);
    checkLinks(root);
    checkModelPath(root);
    checkHandler(root);
    checkOtherFormats(root);
  }
  catch (const std::exception& e)
  {
    std::cout << "FAIL: unexpected exception: " << e.what() << '\n';
    ++g_failures;
  }

  std::error_code ignored;
  std::filesystem::remove_all(root, ignored);

  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
