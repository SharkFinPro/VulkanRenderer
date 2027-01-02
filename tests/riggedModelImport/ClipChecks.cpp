// The checks of reading animations as clips, over glTF files of animations without meshes that they write themselves
#include "RigChecks.h"
#include <glm/trigonometric.hpp>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

  using namespace rigTest;

  struct Channel {
    int node;
    std::string path;
    std::vector<float> times;
    // Of a cubic spline, three for every time: the in-tangent, the value and the out-tangent
    std::vector<float> values;
    std::string interpolation = "LINEAR";
  };

  struct Animation {
    std::string name;
    std::vector<Channel> channels;
  };

  // What the accessors of a file's animations are made of
  struct Buffer {
    std::vector<float> data;
    std::string views;
    std::string accessors;
    int count = 0;

    int add(const std::vector<float>& values,
            const std::string& type,
            const size_t components)
    {
      const std::string comma = count > 0 ? "," : "";
      views += comma + R"({"buffer":0,"byteOffset":)" + std::to_string(data.size() * sizeof(float)) +
               R"(,"byteLength":)" + std::to_string(values.size() * sizeof(float)) + "}";
      accessors += comma + R"({"bufferView":)" + std::to_string(count) + R"(,"componentType":5126,"count":)" +
                   std::to_string(values.size() / components) + R"(,"type":")" + type + "\"}";
      data.insert(data.end(), values.begin(), values.end());

      return count++;
    }
  };

  std::string animationJson(const Animation& animation,
                            Buffer& buffer)
  {
    std::string samplers;
    std::string channels;

    for (size_t i = 0; i < animation.channels.size(); ++i)
    {
      const Channel& channel = animation.channels[i];
      const bool rotation = channel.path == "rotation";
      const bool weights = channel.path == "weights";
      const int input = buffer.add(channel.times, "SCALAR", 1);
      const int output = buffer.add(channel.values, weights ? "SCALAR" : rotation ? "VEC4" : "VEC3",
                                    weights ? 1 : rotation ? 4 : 3);
      const std::string comma = i > 0 ? "," : "";

      samplers += comma + R"({"input":)" + std::to_string(input) + R"(,"output":)" + std::to_string(output) +
                  R"(,"interpolation":")" + channel.interpolation + "\"}";
      channels += comma + R"({"sampler":)" + std::to_string(i) + R"(,"target":{"node":)" +
                  std::to_string(channel.node) + R"(,"path":")" + channel.path + "\"}}";
    }

    const std::string name = animation.name.empty() ? "" : R"("name":")" + animation.name + "\",";

    return "{" + name + R"("samplers":[)" + samplers + R"(],"channels":[)" + channels + "]}";
  }

  // A glTF file with node 0 as its root; returns its path
  std::string writeClipFile(const std::filesystem::path& directory,
                            const std::string& name,
                            const std::string& nodes,
                            const std::vector<Animation>& animations)
  {
    Buffer buffer;
    std::string list;

    for (const Animation& animation : animations)
    {
      list += (list.empty() ? "" : ",") + animationJson(animation, buffer);
    }

    std::ofstream file(directory / (name + ".bin"), std::ios::binary);
    file.write(reinterpret_cast<const char*>(buffer.data.data()),
               static_cast<std::streamsize>(buffer.data.size() * sizeof(float)));

    if (!file)
    {
      throw std::runtime_error("cannot write the buffer of " + name);
    }

    return writeText(directory, name + ".gltf",
      R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"buffers":[{"uri":")" + name +
      R"(.bin","byteLength":)" + std::to_string(buffer.data.size() * sizeof(float)) + R"(}],"bufferViews":[)" +
      buffer.views + R"(],"accessors":[)" + buffer.accessors + R"(],"nodes":[)" + nodes + R"(],"animations":[)" +
      list + "]}").string();
  }

  const std::string s_twoBones = R"({"name":"a","children":[1]},{"name":"b"})";
  const float s_half = std::sqrt(0.5f);

  glm::quat aboutZ(const float degrees)
  {
    return glm::angleAxis(glm::radians(degrees), glm::vec3(0.0f, 0.0f, 1.0f));
  }

  bool isSameTurn(const glm::quat a,
                  const glm::quat b)
  {
    return std::abs(glm::dot(a, b)) > 1.0f - 1e-5f;
  }

  // Whether the file has the clip with that many samples of the bone
  bool hasSamples(const vke::RiggedModelFile& file,
                  const size_t clip,
                  const size_t bone,
                  const size_t samples)
  {
    return clip < file.clips.size() && bone < file.clips[clip].tracks.size() &&
           file.clips[clip].tracks[bone].size() == samples;
  }

  void checkTiming(const vke::RigClip& clip,
                   const float duration,
                   const float sampleRate,
                   const std::string& name)
  {
    check(std::abs(clip.duration - duration) < 1e-5f, name + ": duration");
    check(std::abs(clip.sampleRate - sampleRate) < 1e-3f, name + ": sample rate");
  }

  void checkLinearAndStep(const std::filesystem::path& directory)
  {
    const auto file = readRig(writeClipFile(directory, "basic", s_twoBones, {
      { "turn", { { 0, "rotation", { 0.0f, 0.2f }, { 0, 0, 0, 1, 0, 0, s_half, s_half } } } },
      { "hop", { { 1, "translation", { 0.0f, 4.0f / 30.0f, 1.0f }, { 1, 0, 0, 2, 0, 0, 3, 0, 0 }, "STEP" } } }
    }));

    if (!hasSamples(file, 0, 0, 7) || !hasSamples(file, 1, 1, 31))
    {
      check(false, "basic: the samples of each clip");
      return;
    }

    check(file.clips[0].name == "turn" && file.clips[1].name == "hop", "basic: the names");
    check(file.clips[0].tracks[1].empty() && file.clips[1].tracks[0].empty(), "basic: unmoved bones have no samples");
    checkTiming(file.clips[0], 0.2f, 30.0f, "turn");
    checkTiming(file.clips[1], 1.0f, 30.0f, "hop");

    const auto& turn = file.clips[0].tracks[0];
    check(isSameTurn(turn[0].rotation, s_identity), "turn: the first sample");
    check(isSameTurn(turn[3].rotation, aboutZ(45.0f)), "turn: the middle sample");
    check(isSameTurn(turn[6].rotation, aboutZ(90.0f)), "turn: the last sample");

    const auto& hop = file.clips[1].tracks[1];
    check(isNear(hop[0].translation, { 1.0f, 0.0f, 0.0f }), "hop: the first sample");
    check(isNear(hop[3].translation, { 1.0f, 0.0f, 0.0f }), "hop: before the step");
    // As floats, the key's time comes a little after the sample's
    check(isNear(hop[4].translation, { 2.0f, 0.0f, 0.0f }), "hop: on the step");
    check(isNear(hop[30].translation, { 3.0f, 0.0f, 0.0f }), "hop: the last sample");
  }

  void checkCubic(const std::filesystem::path& directory)
  {
    const std::string path = writeClipFile(directory, "cubic", s_twoBones, { { "spline", {
      { 0, "translation", { 0.0f, 0.5f }, { 0, 0, 0, 0, 0, 0, 4, 0, 0, 0, 2, 0, 1, 0, 0, 0, 0, 0 }, "CUBICSPLINE" },
      { 1, "rotation", { 0.0f, 0.5f },
        { 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 3, 0, 0, 2, 0, 0, 0, 0, s_half, s_half, 0, 0, 0, 0 }, "CUBICSPLINE" }
    } } });
    const auto file = vke::readRiggedModelFile(path.c_str(), s_identity, 4.0f);

    if (!hasSamples(file, 0, 0, 3) || !hasSamples(file, 0, 1, 3))
    {
      check(false, "cubic: three samples");
      return;
    }

    const auto& moved = file.clips[0].tracks[0];
    check(isNear(moved[0].translation, { 0.0f, 0.0f, 0.0f }), "cubic: the first value");
    check(isNear(moved[1].translation, { 0.75f, -0.125f, 0.0f }), "cubic: between the values");
    check(isNear(moved[2].translation, { 1.0f, 0.0f, 0.0f }), "cubic: the last value");

    for (const vke::BoneTransform& sample : file.clips[0].tracks[1])
    {
      check(std::abs(glm::length(sample.rotation) - 1.0f) < 1e-5f, "cubic: a unit rotation");
    }

    check(isSameTurn(file.clips[0].tracks[1][2].rotation, aboutZ(90.0f)), "cubic: the last rotation");
  }

  void checkDurations(const std::filesystem::path& directory)
  {
    const auto file = readRig(writeClipFile(directory, "durations", s_twoBones, {
      { "short", { { 0, "translation", { 0.0f, 0.05f }, { 0, 0, 0, 1, 0, 0 } } } },
      { "still", { { 0, "translation", { 0.0f }, { 5, 0, 0 } } } }
    }));

    if (!hasSamples(file, 0, 0, 3) || !hasSamples(file, 1, 0, 1))
    {
      check(false, "durations: three samples and one");
      return;
    }

    checkTiming(file.clips[0], 0.05f, 40.0f, "short");
    checkTiming(file.clips[1], 0.0f, 30.0f, "still");
    check(isNear(file.clips[0].tracks[0][1].translation, { 0.5f, 0.0f, 0.0f }), "short: the middle");
    check(isNear(file.clips[0].tracks[0][2].translation, { 1.0f, 0.0f, 0.0f }), "short: the end");
    check(isNear(file.clips[1].tracks[0][0].translation, { 5.0f, 0.0f, 0.0f }), "still: the key");
  }

  void checkHemispheres(const std::filesystem::path& directory)
  {
    const std::string path = writeClipFile(directory, "signs", s_twoBones, { { "signs", {
      { 0, "rotation", { 0.0f, 0.1f, 0.2f }, { 0, 0, 0, 1, 0, 0, -s_half, -s_half, 0, 0, 0, 1 } }
    } } });
    const auto file = vke::readRiggedModelFile(path.c_str(), s_identity, 20.0f);

    if (!hasSamples(file, 0, 0, 5))
    {
      check(false, "signs: five samples");
      return;
    }

    const auto& track = file.clips[0].tracks[0];

    for (size_t i = 1; i < track.size(); ++i)
    {
      check(glm::dot(track[i - 1].rotation, track[i].rotation) >= 0.0f, "signs: one hemisphere");
    }

    check(isSameTurn(track[1].rotation, aboutZ(45.0f)), "signs: the shortest path");
  }

  void checkRootOrientation(const std::filesystem::path& directory)
  {
    const std::string path = writeClipFile(directory, "turned", s_twoBones, { { "move", {
      { 0, "translation", { 0.0f }, { 1, 0, 0 } },
      { 1, "translation", { 0.0f }, { 1, 0, 0 } }
    } } });
    const auto file = vke::readRiggedModelFile(path.c_str(), aboutZ(90.0f));

    if (!hasSamples(file, 0, 0, 1) || !hasSamples(file, 0, 1, 1))
    {
      check(false, "turned: one sample a bone");
      return;
    }

    const vke::BoneTransform& root = file.clips[0].tracks[0][0];
    const vke::BoneTransform& child = file.clips[0].tracks[1][0];

    check(isNear(root.translation, { 0.0f, 1.0f, 0.0f }) && isSameTurn(root.rotation, aboutZ(90.0f)),
          "turned: the root has the orientation");
    check(isNear(child.translation, { 1.0f, 0.0f, 0.0f }) && isSameTurn(child.rotation, s_identity),
          "turned: a child does not");
  }

  void checkScaledClips(const std::filesystem::path& directory)
  {
    const auto file = readRig(writeClipFile(directory, "scaled",
      R"({"name":"n","scale":[-1,1,1],"rotation":[0,0,0.70710678,0.70710678],"translation":[5,0,0]})", {
      { "mirror", { { 0, "scale", { 0.0f, 0.1f }, { -1, 1, 1, -1, 1, 1 } } } },
      { "stretch", { { 0, "scale", { 0.0f, 0.1f }, { 1, 2, 1, 1, 2, 1 } } } }
    }));

    if (!hasSamples(file, 0, 0, 4))
    {
      check(false, "mirror clip: four samples");
      return;
    }

    const vke::BoneTransform& sample = file.clips[0].tracks[0][0];
    const std::array<glm::vec3, 3> points {{ { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } }};

    for (const glm::vec3 point : points)
    {
      check(isNear(sample.rotation * (point * sample.scale) + sample.translation, pointInWorld(file, 0, point)),
            "mirror clip: places points as the rest does");
    }

    check(file.warnings == std::vector<std::string> {
      "clip \"stretch\": bone \"n\" has non-uniform scale, which is dropped"
    }, "non-uniform scale: warned once");
  }

  struct MirrorCase {
    const char* name;
    // The node's rotation, if it has one, and scale
    const char* transform;
    // What the clip scales it to, if it does
    std::vector<float> scale;
    // Where the last sample takes the point (1, 2, 3)
    glm::vec3 point;
  };

  // Assimp makes up a rotation key for a node that has none
  void checkMadeUpRotations(const std::filesystem::path& directory)
  {
    const std::vector<MirrorCase> cases {
      { "x", R"("scale":[-1,1,1])", {}, { -1, 2, 3 } },
      { "y", R"("scale":[1,-1,1])", {}, { 1, -2, 3 } },
      { "z", R"("scale":[1,1,-1])", {}, { 1, 2, -3 } },
      { "xy", R"("scale":[-1,-1,1])", {}, { -1, -2, 3 } },
      { "xyz", R"("scale":[-1,-1,-1])", {}, { -1, -2, -3 } },
      { "unmirrored", R"("scale":[-1,1,1])", { -1, 1, 1, 1, 1, 1 }, { 1, 2, 3 } },
      { "hidden", R"("scale":[0,0,0])", { 0, 0, 0, 1, 1, 1 }, { 1, 2, 3 } },
      { "halfTurn", R"("rotation":[1,0,0,0])", { 1, 1, 1, 2, 2, 2 }, { 2, -4, -6 } },
      { "turnedMirror", R"("rotation":[1,0,0,0],"scale":[-1,1,1])", {}, { -1, -2, -3 } }
    };

    for (const MirrorCase& mirror : cases)
    {
      std::vector<Channel> channels { { 0, "translation", { 0.0f, 0.1f }, { 0, 0, 0, 0, 0, 0 } } };

      if (!mirror.scale.empty())
      {
        channels.push_back({ 0, "scale", { 0.0f, 0.1f }, mirror.scale });
      }

      const std::string name = std::string("madeUp_") + mirror.name;
      const auto file = readRig(writeClipFile(directory, name, std::string(R"({"name":"n",)") + mirror.transform + "}",
                                              { { "c", channels } }));

      if (!hasSamples(file, 0, 0, 4))
      {
        check(false, name + ": four samples");
        continue;
      }

      const vke::BoneTransform& last = file.clips[0].tracks[0].back();
      check(isNear(last.rotation * (glm::vec3(1.0f, 2.0f, 3.0f) * last.scale), mirror.point),
            name + ": the last sample");
    }
  }

  // Late in a clip a float time is coarser than a thousandth of a sample
  void checkLateKeys(const std::filesystem::path& directory)
  {
    const std::string path = writeClipFile(directory, "late", s_twoBones, {
      { "late", { { 0, "translation", { 0.0f, 32.004f, 40.0f }, { 1, 0, 0, 2, 0, 0, 3, 0, 0 }, "STEP" } } }
    });
    const auto late = vke::readRiggedModelFile(path.c_str(), s_identity, 1000.0f);
    const auto spanning = readRig(writeClipFile(directory, "long", s_twoBones, {
      { "long", { { 0, "translation", { 0.0f, 15364.0f / 30.0f }, { 1, 0, 0, 2, 0, 0 } } } }
    }));

    check(hasSamples(spanning, 0, 0, 15365), "a long clip: no interval too many");

    if (!hasSamples(late, 0, 0, 40001))
    {
      check(false, "a late key: the samples");
      return;
    }

    const auto& track = late.clips[0].tracks[0];
    check(isNear(track[32003].translation, { 1.0f, 0.0f, 0.0f }), "a late key: before it");
    check(isNear(track[32004].translation, { 2.0f, 0.0f, 0.0f }), "a late key: on it");
  }

  void checkSkipped(const std::filesystem::path& directory)
  {
    const auto file = readRig(writeClipFile(directory, "skipped", R"({"name":"a"},{"name":"out"})", {
      { "x", { { 0, "translation", { 0.0f, 0.1f }, { 1, 0, 0, 1, 0, 0 } },
               { 1, "translation", { 0.0f }, { 1, 0, 0 } },
               { 0, "weights", { 0.0f, 0.1f }, { 0, 1 } } } },
      { "", { { 0, "translation", { 0.0f }, { 1, 0, 0 } } } }
    }));

    check(file.clips.size() == 2 && file.clips[1].name == "clip1", "an unnamed clip: named by its index");
    check(hasSamples(file, 0, 0, 4), "skipped channels: the others are read");
    check(file.warnings == std::vector<std::string> {
      "clip \"x\": \"out\" is no node of the scene, its channel is skipped",
      "clip \"x\": \"a\" has no skin with the shape keys of its weights, which are skipped"
    }, "skipped channels: warned");
  }

  // Two nodes of one name: which channel stays is the importer's order
  void checkRepeatedTarget(const std::filesystem::path& directory)
  {
    const auto file = readRig(writeClipFile(directory, "repeatedTarget",
      R"({"name":"r","children":[1,2]},{"name":"x"},{"name":"x"})", { { "both", {
        { 1, "translation", { 0.0f }, { 1, 0, 0 } },
        { 2, "translation", { 0.0f }, { 1, 0, 0 } }
    } } }));

    check(hasSamples(file, 0, 1, 1) && hasSamples(file, 0, 2, 0), "repeated target: the first node moves");
    check(file.warnings == std::vector<std::string> {
      "several nodes are named \"x\": what is bound by name goes to the first",
      "clip \"both\": several channels move \"x\": one is kept"
    }, "repeated target: warned");
  }

  void checkClipRefusals(const std::filesystem::path& directory)
  {
    const std::string path = writeClipFile(directory, "refused", s_twoBones, {
      { "long", { { 0, "translation", { 0.0f, 1.0f }, { 0, 0, 0, 1, 0, 0 } } } }
    });
    const auto readAt = [&path](const float rate) {
      (void)vke::readRiggedModelFile(path.c_str(), s_identity, rate);
    };
    const std::array<float, 4> rates {
      0.0f, -30.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()
    };

    for (const float rate : rates)
    {
      check(throwsError<std::invalid_argument>([&] { readAt(rate); }, "sampleRate"), "an invalid sample rate");
    }

    const std::string broken = writeClipFile(directory, "broken", s_twoBones, {
      { "nan", { { 0, "translation", { 0.0f, 0.1f }, { 0, 0, 0, std::numeric_limits<float>::quiet_NaN(), 0, 0 } } } }
    });

    check(throwsError<std::runtime_error>([&] { (void)readRig(broken); }, "key that is not finite"),
          "a key that is not finite: refused");
    check(throwsError<std::runtime_error>([&] { readAt(65536.0f); }, "samples"), "too many samples: refused");
  }

} // namespace

namespace rigTest {

  void checkClips(const std::filesystem::path& directory)
  {
    checkLinearAndStep(directory);
    checkCubic(directory);
    checkDurations(directory);
    checkHemispheres(directory);
    checkRootOrientation(directory);
    checkScaledClips(directory);
    checkMadeUpRotations(directory);
    checkLateKeys(directory);
    checkSkipped(directory);
    checkRepeatedTarget(directory);
    checkClipRefusals(directory);
  }

} // namespace rigTest
