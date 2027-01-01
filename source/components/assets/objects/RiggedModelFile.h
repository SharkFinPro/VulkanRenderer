#ifndef VKE_RIGGEDMODELFILE_H
#define VKE_RIGGEDMODELFILE_H

// What a model file has of a skeleton. No device, so it can be checked headless.

namespace vke {

  // Whether the file has animations or a skinned mesh. Throws std::invalid_argument for a null path and
  // std::runtime_error for a file that fails to import. Any thread, several at once.
  [[nodiscard]] bool modelFileHasRig(const char* path);

} // namespace vke

#endif //VKE_RIGGEDMODELFILE_H
