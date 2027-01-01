#ifndef VKE_DRAWRUN_H
#define VKE_DRAWRUN_H

#include <cstdint>
#include <utility>
#include <span>
#include <vector>

namespace vke {

  class Material;
  class Mesh;
  class Model;
  class VolumePalette;

  // Which variant of a pass's pipeline draws something (PipelineManager::bindGraphicsPipeline)
  struct PipelineVariant {
    bool twoSided = false;
    bool alphaCutout = false;

    [[nodiscard]] bool operator==(const PipelineVariant&) const = default;
  };

  // The bits of DrawItem::variant; the cutout one is the higher, so those draws sort last
  inline constexpr uint32_t s_twoSidedVariantBit = 1u;
  inline constexpr uint32_t s_alphaCutoutVariantBit = 2u;

  [[nodiscard]] constexpr uint32_t variantBits(const PipelineVariant variant)
  {
    return (variant.twoSided ? s_twoSidedVariantBit : 0u) | (variant.alphaCutout ? s_alphaCutoutVariantBit : 0u);
  }

  // The width of a level of detail in a draw, which every level a model can have must fit in (s_maxModelLods, asserted in
  // Renderer3D.cpp)
  inline constexpr uint32_t s_drawLevelBits = 4;

  // A draw to be grouped: the object table slot it draws and what neighboring draws must share to be one instanced draw.
  // A key a list does not group by (the material of a shadow list, the mask value of a main pass list) is null or zero.
  struct DrawItem {
    const Model* model;
    const Material* material;
    uint32_t maskValue;
    uint32_t slot;
    // Set instead of the model for a volume surface chunk
    const Mesh* mesh = nullptr;
    // Squared distance from the camera to the item's world bounds, where a list orders its runs front to back
    // (sortRunsFrontToBack); not a grouping key
    float distance = 0.0f;
    // Index of the object's pipeline parameters in the frame's list; zero in a list whose pass doesn't read them
    uint32_t parameters : 26 = 0;
    // The level of detail of the model to draw (Model::draw)
    uint32_t level : s_drawLevelBits = 0;
    // The variant of the pass's pipeline that draws it (variantBits): two-sided, alpha cutout, both or neither. The
    // cutout variant samples the material, so such an item has one in every list.
    uint32_t variant : 2 = 0;
    // The palette a volume surface chunk is drawn with. Not a grouping key: a chunk's mesh belongs to one surface, so
    // items with the same mesh have the same palette
    const VolumePalette* palette = nullptr;
  };

  // A run of draws with equal keys, drawn with one instanced draw. firstInstance is the run's offset into the frame's
  // draw slots, which hold the runs' slots one after the other.
  struct DrawRun {
    const Model* model;
    const Material* material;
    uint32_t maskValue;
    uint32_t firstInstance;
    uint32_t instanceCount;
    uint32_t parameters : 26 = 0;
    uint32_t level : s_drawLevelBits = 0;
    uint32_t variant : 2 = 0;
    const Mesh* mesh = nullptr;
    // From the run's first item (see DrawItem)
    const VolumePalette* palette = nullptr;
  };

  [[nodiscard]] inline PipelineVariant variantOf(const DrawRun& run)
  {
    return { .twoSided = (run.variant & s_twoSidedVariantBit) != 0,
             .alphaCutout = (run.variant & s_alphaCutoutVariantBit) != 0 };
  }

  // parameters, level and variant sit in what was padding, so neither struct grew
  static_assert(sizeof(void*) != 8 || (sizeof(DrawItem) == 48 && sizeof(DrawRun) == 48));

  // Whether buildDrawRuns puts neighboring items into one run
  [[nodiscard]] bool sharesRun(const DrawItem& a,
                               const DrawItem& b);

  // The order buildDrawRuns sorts items into: (maskValue, variant, parameters, material, mesh, model, level, slot),
  // pointers by std::less. A caller building many lists from the same candidates can sort them once with it, and
  // buildDrawRuns then finds each list already in order.
  [[nodiscard]] bool drawsBefore(const DrawItem& a,
                                 const DrawItem& b);

  // Sorts the items by (maskValue, variant, parameters, material, mesh, model, level, slot) unless they already are in
  // that order (drawsBefore), writes their slots to drawSlots starting at offset, and appends one run per distinct
  // (maskValue, variant, parameters, material, mesh, model, level) to runs. Returns the offset after the last slot
  // written. Items that don't fit in drawSlots are left out, so nothing is written past its end. The slot is the last
  // key, so the order within a run is the submission order without a stable sort, which would allocate.
  [[nodiscard]] uint32_t buildDrawRuns(std::vector<DrawItem>& items,
                                       std::span<uint32_t> drawSlots,
                                       uint32_t offset,
                                       std::vector<DrawRun>& runs);

  // Reorders runs, just built by buildDrawRuns from items (still in the order it left them, its slots written from offset),
  // nearest first by the smallest distance among each run's items. An opaque, depth-tested list drawn this way lets the
  // early depth test reject what the nearer runs hide before it is shaded, where the grouping order is unrelated to depth.
  // The runs' slots are unchanged, so each run still draws the same instances. scratch is reused storage.
  void sortRunsFrontToBack(const std::vector<DrawItem>& items,
                           uint32_t offset,
                           std::vector<DrawRun>& runs,
                           std::vector<std::pair<float, DrawRun>>& scratch);

} // namespace vke

#endif //VKE_DRAWRUN_H
