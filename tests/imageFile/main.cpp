// Headless checks of loadImageFile, the cube map face rule and the glyph atlas layout. Image files are written to a
// temp directory. No engine, no GPU: ctest runs this.
#include "source/components/assets/fonts/GlyphAtlasLayout.h"
#include "source/components/assets/textures/ImageFile.h"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>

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

  std::string writeFile(const std::filesystem::path& directory,
                        const std::string& name,
                        const std::string& bytes)
  {
    const auto path = directory / name;
    std::ofstream file(path, std::ios::binary);
    file << bytes;

    if (!file)
    {
      throw std::runtime_error("cannot write fixture " + path.string());
    }

    return path.string();
  }

  std::string ppmHeader(const uint32_t width,
                        const uint32_t height)
  {
    return "P6\n" + std::to_string(width) + " " + std::to_string(height) + "\n255\n";
  }

  std::string ppm(const uint32_t width,
                  const uint32_t height)
  {
    return ppmHeader(width, height) + std::string(static_cast<std::size_t>(width) * height * 3, '\x40');
  }

  // The message of the std::runtime_error that call throws, or nothing
  template <typename Call>
  std::string errorOf(Call&& call)
  {
    try
    {
      call();
    }
    catch (const std::runtime_error& e)
    {
      std::cout << "  (threw: " << e.what() << ")\n";
      return e.what();
    }

    return {};
  }

  std::string loadError(const std::string& path,
                        const uint32_t maxDimension = 16)
  {
    return errorOf([&] { (void)vke::loadImageFile(path, maxDimension); });
  }

  bool contains(const std::string& text,
                const std::string& part)
  {
    return text.find(part) != std::string::npos;
  }

  void checkValidImage(const std::filesystem::path& directory)
  {
    const std::string pixels { '\x01', '\x02', '\x03', '\x04', '\x05', '\x06' };
    const auto path = writeFile(directory, "valid.ppm", ppmHeader(2, 1) + pixels);
    const auto image = vke::loadImageFile(path, 16);

    check(image.width == 2 && image.height == 1, "valid: size");
    check(image.byteCount() == 8, "valid: byte count");

    constexpr unsigned char expected[] { 1, 2, 3, 255, 4, 5, 6, 255 };
    bool equal = true;

    for (std::size_t i = 0; i < 8; ++i)
    {
      equal = equal && image.pixels.get()[i] == expected[i];
    }

    check(equal, "valid: texels are RGBA");

    const vke::ImageFile large { .pixels = nullptr, .width = 65536, .height = 65536 };
    check(large.byteCount() == (uint64_t{ 1 } << 34), "byte count past 32 bits is exact");
  }

  void checkUnreadable(const std::filesystem::path& directory)
  {
    const auto full = ppm(4, 4);
    const std::string paths[] {
      (directory / "missing.ppm").string(),
      writeFile(directory, "empty.ppm", ""),
      writeFile(directory, "garbage.ppm", "this is not an image"),
      writeFile(directory, "truncated.ppm", full.substr(0, full.size() - 5))
    };

    for (const std::string& path : paths)
    {
      const std::string message = loadError(path);
      const std::string prefix = "Failed to load image " + path + ": ";

      check(message.starts_with(prefix) && message.size() > prefix.size(), path + ": path and reason");
    }
  }

  void checkLimit(const std::filesystem::path& directory)
  {
    const auto wide = writeFile(directory, "wide.ppm", ppm(9, 1));
    const auto high = writeFile(directory, "high.ppm", ppm(1, 9));
    const auto exact = writeFile(directory, "exact.ppm", ppm(8, 8));

    check(loadError(wide, 8) == "Image " + wide + " is 9 x 1, larger than the device's limit of 8 x 8",
          "one too wide: refused with both sizes");
    check(loadError(high, 8) == "Image " + high + " is 1 x 9, larger than the device's limit of 8 x 8",
          "one too high: refused with both sizes");
    check(vke::loadImageFile(exact, 8).width == 8, "exactly the limit loads");

    // No texels at all: decoding it would report a truncated file instead
    const auto enormous = writeFile(directory, "enormous.ppm", ppmHeader(1000000, 1000000));
    check(contains(loadError(enormous, 16384), "1000000 x 1000000, larger than"),
          "enormous header: refused before decoding");
  }

  void checkCubeFaces()
  {
    const auto faceError = [](const uint32_t width, const uint32_t height) {
      return errorOf([&] { vke::requireCubeFace("face.bmp", width, height, 8); });
    };

    check(faceError(8, 8).empty(), "matching square face accepted");

    const auto other = faceError(4, 4);
    check(contains(other, "face.bmp") && contains(other, "4 x 4") && contains(other, "8 x 8"),
          "face of another size: path and both sizes");

    const auto oblong = faceError(8, 4);
    check(contains(oblong, "face.bmp") && contains(oblong, "8 x 4"), "oblong face: path and size");
  }

  void checkAtlasLayout()
  {
    const auto printable = vke::layoutGlyphAtlas(95, 12, 20);
    check(printable.glyphsPerRow == 10 && printable.width == 120 && printable.height == 200, "95 glyphs: 10 per row");

    check(vke::layoutGlyphAtlas(100, 1, 1).glyphsPerRow == 10, "a full square");
    check(vke::layoutGlyphAtlas(101, 1, 1).glyphsPerRow == 11, "one more than a square");

    const auto none = vke::layoutGlyphAtlas(0, 0, 0);
    check(none.width == 0 && none.height == 0, "no glyphs: empty atlas");

    const auto huge = vke::layoutGlyphAtlas(4000000, 3000000, 1);
    check(huge.width == 6000000000ull, "width past 32 bits is exact");
  }

} // namespace

int main()
{
  const auto directory = std::filesystem::temp_directory_path() /
    ("vke_imageFile_" + std::to_string(std::random_device {}()));
  std::filesystem::create_directories(directory);

  try
  {
    checkValidImage(directory);
    checkUnreadable(directory);
    checkLimit(directory);
    checkCubeFaces();
    checkAtlasLayout();
  }
  catch (const std::exception& e)
  {
    std::cout << "FAIL: unexpected exception: " << e.what() << '\n';
    ++g_failures;
  }

  std::error_code ignored;
  std::filesystem::remove_all(directory, ignored);

  std::cout << g_checks << " checks, " << g_failures << " failures\n";
  return g_failures == 0 ? 0 : 1;
}
