// The checks of blending poses, over poses and bones made in memory
#include "RigChecks.h"
#include "source/components/assets/objects/RigPose.h"
#include <glm/trigonometric.hpp>
#include <glm/vec3.hpp>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

  using namespace rigTest;

  using Pose = std::vector<vke::BoneTransform>;

  const float s_nan = std::numeric_limits<float>::quiet_NaN();
  const float s_infinity = std::numeric_limits<float>::infinity();
  const float s_max = std::numeric_limits<float>::max();

  glm::quat aboutZ(const float degrees)
  {
    return glm::angleAxis(glm::radians(degrees), glm::vec3(0.0f, 0.0f, 1.0f));
  }

  glm::quat scaled(const glm::quat rotation,
                   const float factor)
  {
    return { rotation.w * factor, rotation.x * factor, rotation.y * factor, rotation.z * factor };
  }

  vke::BoneTransform at(const float degrees,
                        const glm::vec3 translation = { 1.0f, 0.0f, 0.0f },
                        const float scale = 1.0f)
  {
    return { .rotation = aboutZ(degrees), .translation = translation, .scale = scale };
  }

  // A quaternion and its negation turn alike
  bool isAlike(const vke::BoneTransform& a,
               const vke::BoneTransform& b)
  {
    return std::abs(glm::dot(a.rotation, b.rotation)) > 1.0f - 1e-5f && isNear(a.translation, b.translation) &&
           std::abs(a.scale - b.scale) < 1e-5f;
  }

  bool isAlike(const Pose& a,
               const Pose& b)
  {
    if (a.size() != b.size())
    {
      return false;
    }

    for (size_t i = 0; i < a.size(); ++i)
    {
      if (!isAlike(a[i], b[i]))
      {
        return false;
      }
    }

    return true;
  }

  bool isUnit(const glm::quat rotation)
  {
    return std::abs(glm::length(rotation) - 1.0f) < 1e-5f;
  }

  Pose between(const Pose& from,
               const Pose& to,
               const float weight)
  {
    Pose blended(from.size());
    vke::blendPoses(from, to, weight, blended);

    return blended;
  }

  // Of single bone poses
  vke::BoneTransform meanOfThree(const std::array<vke::BoneTransform, 3>& bones,
                                 const std::array<float, 3>& weights)
  {
    const std::array<vke::WeightedPose, 3> poses {{
      { .pose = std::span(&bones[0], 1), .weight = weights[0] },
      { .pose = std::span(&bones[1], 1), .weight = weights[1] },
      { .pose = std::span(&bones[2], 1), .weight = weights[2] }
    }};
    vke::BoneTransform blended;
    vke::blendPoses(poses, std::span(&blended, 1));

    return blended;
  }

  void checkTwo()
  {
    const Pose from { at(0.0f, { 1.0f, 0.0f, 0.0f }, 1.0f) };
    const Pose to { at(90.0f, { 3.0f, 2.0f, 0.0f }, 2.0f) };

    check(isAlike(between(from, to, 0.0f), from), "blend: weight 0 is from");
    check(isAlike(between(from, to, 0.5f), { at(45.0f, { 2.0f, 1.0f, 0.0f }, 1.5f) }), "blend: halfway");
    check(isAlike(between(from, to, 1.0f), to), "blend: weight 1 is to");

    Pose negated = to;
    negated[0].rotation = scaled(negated[0].rotation, -1.0f);
    check(isAlike(between(from, negated, 0.5f), between(from, to, 0.5f)), "blend: the shortest way");

    Pose longer = to;
    longer[0].rotation = scaled(longer[0].rotation, 3.0f);
    const Pose blended = between(from, longer, 0.5f);
    check(isAlike(blended, between(from, to, 0.5f)), "blend: a rotation that is not unit weighs no more");
    check(isUnit(blended[0].rotation), "blend: the result is unit");
    check(isUnit(between(from, longer, 1.0f)[0].rotation), "blend: and so is one of a single input");
  }

  std::array<vke::RigBone, 3> limb()
  {
    return {{
      { .name = "upperArm", .parent = -1, .rest = {} },
      { .name = "forearm", .parent = 0, .rest = {} },
      { .name = "tip", .parent = 1, .rest = {} }
    }};
  }

  Pose bent(const float degrees)
  {
    return { at(degrees, { 0.0f, 0.0f, 0.0f }), at(degrees), at(0.0f) };
  }

  void checkLengths(const Pose& model,
                    const std::string& name)
  {
    check(std::abs(glm::distance(model[0].translation, model[1].translation) - 1.0f) < 1e-4f, name + ": upper arm");
    check(std::abs(glm::distance(model[1].translation, model[2].translation) - 1.0f) < 1e-4f, name + ": forearm");

    for (const vke::BoneTransform& bone : model)
    {
      check(std::abs(bone.scale - 1.0f) < 1e-5f, name + ": scale");
    }
  }

  void checkNoCollapse()
  {
    const auto bones = limb();
    const Pose from = bent(0.0f);
    const Pose to = bent(170.0f);

    for (int step = 0; step <= 10; ++step)
    {
      Pose model = between(from, to, static_cast<float>(step) / 10.0f);
      vke::resolveModelPose(bones, model, model);
      checkLengths(model, "limb at step " + std::to_string(step));
    }

    // The control: the mean of the resolved poses' elbows is close to the shoulder
    Pose first(3);
    Pose second(3);
    vke::resolveModelPose(bones, from, first);
    vke::resolveModelPose(bones, to, second);
    const glm::vec3 elbow = 0.5f * (first[1].translation + second[1].translation);
    check(glm::length(elbow) < 0.5f, "limb: blending model space would shorten it");
  }

  void checkMany()
  {
    const std::array<vke::BoneTransform, 3> bones {
      at(0.0f, { 1.0f, 0.0f, 0.0f }, 1.0f), at(40.0f, { 0.0f, 1.0f, 0.0f }, 2.0f),
      at(80.0f, { 0.0f, 0.0f, 1.0f }, 3.0f)
    };

    check(isAlike(meanOfThree(bones, { 1.0f, 1.0f, 2.0f }), meanOfThree(bones, { 0.25f, 0.25f, 0.5f })),
          "many: the weights are divided by their total");
    check(isNear(meanOfThree(bones, { 1.0f, 1.0f, 2.0f }).translation, { 0.25f, 0.25f, 0.5f }),
          "many: the mean by weight");
    check(isAlike(meanOfThree({ bones[1], bones[1], bones[1] }, { 1.0f, 2.0f, 3.0f }), bones[1]),
          "many: equal poses give that pose");

    const vke::BoneTransform broken { .rotation = { s_nan, s_nan, s_nan, s_nan },
                                      .translation = { s_nan, s_nan, s_nan },
                                      .scale = s_nan };
    check(isAlike(meanOfThree({ broken, bones[1], broken }, { 0.0f, 1.0f, 0.0f }), bones[1]),
          "many: a pose of weight 0 is not read into the result");

    const std::array<vke::WeightedPose, 2> pair {{
      { .pose = std::span(&bones[0], 1), .weight = 0.7f },
      { .pose = std::span(&bones[2], 1), .weight = 0.3f }
    }};
    Pose blended(1);
    vke::blendPoses(pair, blended);
    check(isAlike(blended, between({ bones[0] }, { bones[2] }, 0.3f)), "many: two agree with the pair's call");
  }

  // The last is further than 180 degrees from the first, but not from the mean of the first two
  void checkFarApart()
  {
    const vke::BoneTransform blended = meanOfThree({ at(0.0f), at(110.0f), at(220.0f) }, { 1.0f, 1.0f, 1.0f });

    check(isUnit(blended.rotation), "many: rotations far apart give a unit one");
    check(isAlike(blended, at(110.0f)), "many: and the one in their middle");
  }

  // Within 180 degrees of each other the order does not matter, whatever the signs of the quaternions
  void checkOrder()
  {
    vke::BoneTransform negated = at(80.0f);
    negated.rotation = scaled(negated.rotation, -1.0f);
    const vke::BoneTransform expected = meanOfThree({ at(-90.0f), at(0.0f), at(80.0f) }, { 0.5f, 0.2f, 0.3f });

    check(isAlike(meanOfThree({ negated, at(-90.0f), at(0.0f) }, { 0.3f, 0.5f, 0.2f }), expected), "order: last first");
    check(isAlike(meanOfThree({ at(0.0f), negated, at(-90.0f) }, { 0.2f, 0.3f, 0.5f }), expected), "order: first last");
  }

  // Aligned with the first pose instead of the running sum, the first of these would turn to -30 degrees
  void checkFadeOut()
  {
    const std::array<vke::BoneTransform, 3> bones { at(0.0f), at(100.0f), at(200.0f) };

    check(isAlike(meanOfThree(bones, { 1e-4f, 0.5f, 0.5f }), at(150.0f)), "fade out: nearly gone");
    check(isAlike(meanOfThree(bones, { 0.0f, 0.5f, 0.5f }), at(150.0f)), "fade out: gone");
  }

  void checkInPlace()
  {
    const Pose from { at(10.0f), at(20.0f, { 0.0f, 2.0f, 0.0f }) };
    const Pose to { at(70.0f, { 3.0f, 0.0f, 0.0f }), at(-40.0f) };
    const Pose expected = between(from, to, 0.3f);

    Pose first = from;
    vke::blendPoses(first, to, 0.3f, first);
    check(isAlike(first, expected), "in place: over from");

    Pose second = to;
    vke::blendPoses(from, second, 0.3f, second);
    check(isAlike(second, expected), "in place: over to");

    const std::array<vke::WeightedPose, 2> poses {{ { .pose = from, .weight = 0.7f }, { .pose = to, .weight = 0.3f } }};
    Pose many(2);
    vke::blendPoses(poses, many);
    check(isAlike(many, expected), "in place: many agree");
  }

  void checkInPlaceLayer()
  {
    const Pose base { at(10.0f), at(20.0f, { 0.0f, 2.0f, 0.0f }) };
    const Pose layer { at(70.0f, { 3.0f, 0.0f, 0.0f }), at(-40.0f) };
    const std::array<float, 2> mask { 1.0f, 0.5f };
    Pose expected(2);
    vke::layerPose(base, layer, mask, 0.6f, expected);

    Pose first = base;
    vke::layerPose(first, layer, mask, 0.6f, first);
    check(isAlike(first, expected), "in place: over base");

    Pose second = layer;
    vke::layerPose(base, second, mask, 0.6f, second);
    check(isAlike(second, expected), "in place: over layer");

    Pose third = base;
    const std::array<vke::WeightedPose, 2> poses {{ { .pose = third, .weight = 1.0f },
                                                    { .pose = layer, .weight = 1.0f } }};
    const Pose mean = between(base, layer, 0.5f);
    vke::blendPoses(poses, third);
    check(isAlike(third, mean), "in place: over one of many");
  }

  // body, an upper arm with a forearm, and another arm after them
  std::array<vke::RigBone, 4> arms()
  {
    return {{
      { .name = "body", .parent = -1, .rest = {} },
      { .name = "upperArm", .parent = 0, .rest = {} },
      { .name = "forearm", .parent = 1, .rest = {} },
      { .name = "otherArm", .parent = 0, .rest = {} }
    }};
  }

  void checkSubtree()
  {
    const auto bones = arms();

    check(vke::subtreeWeights(bones, 1) == std::vector<float> { 0.0f, 1.0f, 1.0f, 0.0f }, "subtree: an arm");
    check(vke::subtreeWeights(bones, 2) == std::vector<float> { 0.0f, 0.0f, 1.0f, 0.0f }, "subtree: a leaf");
    check(vke::subtreeWeights(bones, 0) == std::vector<float> { 1.0f, 1.0f, 1.0f, 1.0f }, "subtree: everything");
  }

  void checkLayer()
  {
    const Pose base(4, at(10.0f, { 1.0f, 0.0f, 0.0f }, 1.0f));
    const Pose layer(4, at(50.0f, { 5.0f, 0.0f, 0.0f }, 3.0f));
    std::vector<float> mask = vke::subtreeWeights(arms(), 1);
    Pose blended(4);

    vke::layerPose(base, layer, mask, 1.0f, blended);
    check(isAlike(blended, { base[0], layer[1], layer[2], base[3] }), "layer: the masked bones go to the layer");

    const vke::BoneTransform half = at(30.0f, { 3.0f, 0.0f, 0.0f }, 2.0f);
    vke::layerPose(base, layer, mask, 0.5f, blended);
    check(isAlike(blended, { base[0], half, half, base[3] }), "layer: halfway");

    mask[2] = 0.5f;
    vke::layerPose(base, layer, mask, 0.5f, blended);
    glm::quat quarter = aboutZ(10.0f) * 0.75f + aboutZ(50.0f) * 0.25f;
    quarter = glm::normalize(quarter);
    check(isAlike(blended[2], { .rotation = quarter, .translation = { 2.0f, 0.0f, 0.0f }, .scale = 1.5f }),
          "layer: a bone's weight multiplies");
    check(isAlike(blended[1], half), "layer: and only its own bone's");
  }

  // What a refused call must leave in its output
  const vke::BoneTransform s_untouched = at(33.0f, { 7.0f, 8.0f, 9.0f }, 5.0f);

  bool isUntouched(const Pose& pose)
  {
    for (const vke::BoneTransform& bone : pose)
    {
      if (bone.rotation != s_untouched.rotation || bone.translation != s_untouched.translation ||
          bone.scale != s_untouched.scale)
      {
        return false;
      }
    }

    return true;
  }

  bool isManyRefused(const std::span<const vke::WeightedPose> poses,
                     const size_t size = 2)
  {
    Pose out(size, s_untouched);

    return throwsError<std::invalid_argument>([&] { vke::blendPoses(poses, out); }, "blendPoses: ") && isUntouched(out);
  }

  bool areWeightsRefused(const float first,
                         const float second)
  {
    const Pose pose(2, at(10.0f));
    const std::array<vke::WeightedPose, 2> poses {{ { .pose = pose, .weight = first },
                                                    { .pose = pose, .weight = second } }};

    return isManyRefused(poses);
  }

  void checkManyRefusals()
  {
    check(!areWeightsRefused(1.0f, 0.0f), "refused: a good call of many is not");
    check(areWeightsRefused(0.0f, 0.0f), "refused: all weights 0");
    check(areWeightsRefused(1.0f, -0.5f), "refused: a negative weight");
    check(areWeightsRefused(1.0f, s_nan), "refused: a weight that is not a number");
    check(areWeightsRefused(1.0f, s_infinity), "refused: an infinite weight");
    check(areWeightsRefused(s_max, s_max), "refused: a total that overflows");
    check(isManyRefused({}), "refused: no poses");

    const Pose two(2);
    const Pose three(3);
    const std::array<vke::WeightedPose, 2> differ {{ { .pose = two, .weight = 1.0f },
                                                     { .pose = three, .weight = 0.0f } }};
    const std::array<vke::WeightedPose, 1> one {{ { .pose = two, .weight = 1.0f } }};
    check(isManyRefused(differ), "refused: a pose of another size, even of weight 0");
    check(isManyRefused(one, 3), "refused: an output of another size");
  }

  bool isPairRefused(const size_t from,
                     const size_t to,
                     const size_t out,
                     const float weight)
  {
    Pose blended(out, s_untouched);

    return throwsError<std::invalid_argument>([&] { vke::blendPoses(Pose(from), Pose(to), weight, blended); },
                                              "blendPoses: ") &&
           isUntouched(blended);
  }

  void checkPairRefusals()
  {
    check(!isPairRefused(2, 2, 2, 0.5f), "refused: a good pair is not");
    check(isPairRefused(3, 2, 2, 0.5f), "refused: from of another size");
    check(isPairRefused(2, 3, 2, 0.5f), "refused: to of another size");
    check(isPairRefused(2, 2, 3, 0.5f), "refused: a pair's output of another size");

    for (const float weight : { 1.1f, -0.1f, s_nan })
    {
      check(isPairRefused(2, 2, 2, weight), "refused: a pair's weight out of range");
    }
  }

  // The sizes of base, layer, the bone weights and the output
  bool isLayerRefused(const std::array<size_t, 4>& sizes,
                      const float weight,
                      const float lastBoneWeight = 1.0f)
  {
    std::vector<float> mask(sizes[2], 1.0f);
    mask.back() = lastBoneWeight;
    Pose blended(sizes[3], s_untouched);

    return throwsError<std::invalid_argument>(
             [&] { vke::layerPose(Pose(sizes[0]), Pose(sizes[1]), mask, weight, blended); }, "layerPose: ") &&
           isUntouched(blended);
  }

  void checkLayerRefusals()
  {
    check(!isLayerRefused({ 2, 2, 2, 2 }, 0.5f), "refused: a good layer is not");
    check(isLayerRefused({ 3, 2, 2, 2 }, 0.5f), "refused: base of another size");
    check(isLayerRefused({ 2, 3, 2, 2 }, 0.5f), "refused: layer of another size");
    check(isLayerRefused({ 2, 2, 3, 2 }, 0.5f), "refused: bone weights of another size");
    check(isLayerRefused({ 2, 2, 2, 3 }, 0.5f), "refused: a layer's output of another size");

    for (const float weight : { 1.1f, -0.1f, s_nan })
    {
      check(isLayerRefused({ 2, 2, 2, 2 }, weight), "refused: a layer's weight out of range");
      check(isLayerRefused({ 2, 2, 2, 2 }, 0.5f, weight), "refused: a bone's weight out of range");
    }
  }

  void checkSubtreeRefusals()
  {
    auto bones = arms();
    const auto refused = [&bones](const size_t root) {
      return throwsError<std::invalid_argument>([&] { static_cast<void>(vke::subtreeWeights(bones, root)); },
                                                "subtreeWeights: ");
    };

    check(!refused(3), "refused: the last bone is a good root");
    check(refused(4), "refused: a root out of range");

    bones[2].parent = 2;
    check(refused(0), "refused: a parent that is not below its bone");
  }

} // namespace

namespace rigTest {

  void checkBlends()
  {
    checkTwo();
    checkNoCollapse();
    checkMany();
    checkFarApart();
    checkOrder();
    checkFadeOut();
    checkInPlace();
    checkInPlaceLayer();
    checkSubtree();
    checkLayer();
    checkManyRefusals();
    checkPairRefusals();
    checkLayerRefusals();
    checkSubtreeRefusals();
  }

} // namespace rigTest
