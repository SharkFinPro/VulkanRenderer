set(TESTS
  2D
  clouds
  conveyor
  crosses
  cubeMap
  customTitleBar
  cutout
  glass
  magicLens
  manyLights
  manyObjects
  memoryStress
  meshStream
  mousePicking
  multiView
  objectLoading
  particleEmitters
  particleSimulation
  rayTracing
  renderObject
  riggedModel
  shadows
  sky
  smoke
  snake
  swordfern
  twoSided
  volumeSeams
  volumeSurface
  walkingCrowd
)

foreach(test ${TESTS})
  add_subdirectory(${test})

  # Compile against the engine's precompiled header instead of re-parsing Vulkan-Hpp. Reuse needs the library's
  # exact compile options, so the tests take its PIC flag (POSITION_INDEPENDENT_CODE would give executables -fPIE).
  target_compile_options(${test} PRIVATE ${CMAKE_CXX_COMPILE_OPTIONS_PIC})
  target_precompile_headers(${test} REUSE_FROM VulkanEngine)
endforeach()

# Create a custom target that builds all projects
add_custom_target(build_all
  DEPENDS ${TESTS}
  COMMENT "Building all tests"
)

# Headless checks: no engine, no GPU. They compile the sources they check instead of linking VulkanEngine, whose
# shared library needs the Vulkan loader at load time, and run under ctest.
add_subdirectory(agentDocs)
add_test(NAME agentDocs COMMAND agentDocs)
add_dependencies(build_all agentDocs)

add_subdirectory(blueNoise)
add_test(NAME blueNoise COMMAND blueNoise)
add_dependencies(build_all blueNoise)

add_subdirectory(blendStates)
add_test(NAME blendStates COMMAND blendStates)
add_dependencies(build_all blendStates)

add_subdirectory(cameraKeys)
add_test(NAME cameraKeys COMMAND cameraKeys)
add_dependencies(build_all cameraKeys)

add_subdirectory(cloudMarch)
add_test(NAME cloudMarch COMMAND cloudMarch)
add_dependencies(build_all cloudMarch)

add_subdirectory(curtainNormals)
add_test(NAME curtainNormals COMMAND curtainNormals)
add_dependencies(build_all curtainNormals)

add_subdirectory(cullingMath)
add_test(NAME cullingMath COMMAND cullingMath)
add_dependencies(build_all cullingMath)

add_subdirectory(draw2DRuns)
add_test(NAME draw2DRuns COMMAND draw2DRuns)
add_dependencies(build_all draw2DRuns)

add_subdirectory(blockCompression)
add_test(NAME blockCompression COMMAND blockCompression)
add_dependencies(build_all blockCompression)

add_subdirectory(derivedDataCache)
add_test(NAME derivedDataCache COMMAND derivedDataCache)
# A cache that never comes to rest fails here instead of hanging
set_tests_properties(derivedDataCache PROPERTIES TIMEOUT 120)
add_dependencies(build_all derivedDataCache)

add_subdirectory(directionalShadow)
add_test(NAME directionalShadow COMMAND directionalShadow)
add_dependencies(build_all directionalShadow)

add_subdirectory(deviceRanking)
add_test(NAME deviceRanking COMMAND deviceRanking)
add_dependencies(build_all deviceRanking)

add_subdirectory(drawRuns)
add_test(NAME drawRuns COMMAND drawRuns)
add_dependencies(build_all drawRuns)

add_subdirectory(keptShadowLists)
add_test(NAME keptShadowLists COMMAND keptShadowLists)
add_dependencies(build_all keptShadowLists)

add_subdirectory(multisampling)
add_test(NAME multisampling COMMAND multisampling)
add_dependencies(build_all multisampling)

add_subdirectory(objectFlags)
add_test(NAME objectFlags COMMAND objectFlags)
add_dependencies(build_all objectFlags)

add_subdirectory(imageFile)
add_test(NAME imageFile COMMAND imageFile)
add_dependencies(build_all imageFile)

add_subdirectory(lodSelection)
add_test(NAME lodSelection COMMAND lodSelection)
add_dependencies(build_all lodSelection)

add_subdirectory(textureResidency)
add_test(NAME textureResidency COMMAND textureResidency)
add_dependencies(build_all textureResidency)

add_subdirectory(modelLod)
add_test(NAME modelLod COMMAND modelLod)
add_dependencies(build_all modelLod)

add_subdirectory(modelResidency)
add_test(NAME modelResidency COMMAND modelResidency)
add_dependencies(build_all modelResidency)

add_subdirectory(mipChain)
add_test(NAME mipChain COMMAND mipChain)
add_dependencies(build_all mipChain)

add_subdirectory(modelImport)
add_test(NAME modelImport COMMAND modelImport)
add_dependencies(build_all modelImport)

add_subdirectory(modelReferences)
add_test(NAME modelReferences COMMAND modelReferences)
add_dependencies(build_all modelReferences)

add_subdirectory(rigBones)
add_test(NAME rigBones COMMAND rigBones)
add_dependencies(build_all rigBones)

add_subdirectory(riggedModelImport)
add_test(NAME riggedModelImport COMMAND riggedModelImport)
add_dependencies(build_all riggedModelImport)

add_subdirectory(particleBounds)
add_test(NAME particleBounds COMMAND particleBounds)
add_dependencies(build_all particleBounds)

add_subdirectory(particleEmitter)
add_test(NAME particleEmitter COMMAND particleEmitter)
add_dependencies(build_all particleEmitter)

add_subdirectory(particleParams)
add_test(NAME particleParams COMMAND particleParams)
add_dependencies(build_all particleParams)

add_subdirectory(particleSort)
add_test(NAME particleSort COMMAND particleSort)
add_dependencies(build_all particleSort)

add_subdirectory(presentMode)
add_test(NAME presentMode COMMAND presentMode)
add_dependencies(build_all presentMode)

add_subdirectory(surfaceFormat)
add_test(NAME surfaceFormat COMMAND surfaceFormat)
add_dependencies(build_all surfaceFormat)

add_subdirectory(fog)
add_test(NAME fog COMMAND fog)
add_dependencies(build_all fog)

add_subdirectory(foliageLayout)
add_test(NAME foliageLayout COMMAND foliageLayout)
add_dependencies(build_all foliageLayout)

add_subdirectory(frameLimiter)
add_test(NAME frameLimiter COMMAND frameLimiter)
add_dependencies(build_all frameLimiter)

add_subdirectory(frameTimeline)
add_test(NAME frameTimeline COMMAND frameTimeline)
add_dependencies(build_all frameTimeline)

add_subdirectory(postChain)
add_test(NAME postChain COMMAND postChain)
add_dependencies(build_all postChain)

add_subdirectory(exposure)
add_test(NAME exposure COMMAND exposure)
add_dependencies(build_all exposure)

add_subdirectory(bloom)
add_test(NAME bloom COMMAND bloom)
add_dependencies(build_all bloom)

add_subdirectory(gbuffer)
add_test(NAME gbuffer COMMAND gbuffer)
add_dependencies(build_all gbuffer)

add_subdirectory(deferred)
add_test(NAME deferred COMMAND deferred)
add_dependencies(build_all deferred)

add_subdirectory(velocity)
add_test(NAME velocity COMMAND velocity)
add_dependencies(build_all velocity)

add_subdirectory(temporal)
add_test(NAME temporal COMMAND temporal)
add_dependencies(build_all temporal)

add_subdirectory(frameStatistics)
add_test(NAME frameStatistics COMMAND frameStatistics)
add_dependencies(build_all frameStatistics)

add_subdirectory(jobPool)
add_test(NAME jobPool COMMAND jobPool)
# A regression that deadlocks (say, drain holding its lock while a callback pushes) fails here instead of hanging
set_tests_properties(jobPool PROPERTIES TIMEOUT 120)
add_dependencies(build_all jobPool)

add_subdirectory(viewRecording)
add_test(NAME viewRecording COMMAND viewRecording)
set_tests_properties(viewRecording PROPERTIES TIMEOUT 120)
add_dependencies(build_all viewRecording)

add_subdirectory(titleBarHitTest)
add_test(NAME titleBarHitTest COMMAND titleBarHitTest)
add_dependencies(build_all titleBarHitTest)

add_subdirectory(windowPlacement)
add_test(NAME windowPlacement COMMAND windowPlacement)
add_dependencies(build_all windowPlacement)

if (WIN32)
  add_subdirectory(resumableCall)
  add_test(NAME resumableCall COMMAND resumableCall)
  add_dependencies(build_all resumableCall)
endif()

add_subdirectory(lightRange)
add_test(NAME lightRange COMMAND lightRange)
add_dependencies(build_all lightRange)

add_subdirectory(lightCull)
add_test(NAME lightCull COMMAND lightCull)
add_dependencies(build_all lightCull)

add_subdirectory(lightTiles)
add_test(NAME lightTiles COMMAND lightTiles)
add_dependencies(build_all lightTiles)

add_subdirectory(lightHierarchy)
add_test(NAME lightHierarchy COMMAND lightHierarchy)
# A tree the walk goes round in fails here instead of hanging
set_tests_properties(lightHierarchy PROPERTIES TIMEOUT 120)
add_dependencies(build_all lightHierarchy)

add_subdirectory(lightSelection)
add_test(NAME lightSelection COMMAND lightSelection)
add_dependencies(build_all lightSelection)

add_subdirectory(lightBuffers)
add_test(NAME lightBuffers COMMAND lightBuffers)
add_dependencies(build_all lightBuffers)

add_subdirectory(shadowFade)
add_test(NAME shadowFade COMMAND shadowFade)
add_dependencies(build_all shadowFade)

add_subdirectory(shadowQuality)
add_test(NAME shadowQuality COMMAND shadowQuality)
add_dependencies(build_all shadowQuality)

add_subdirectory(shadowImpact)
add_test(NAME shadowImpact COMMAND shadowImpact)
add_dependencies(build_all shadowImpact)

add_subdirectory(lightValues)
add_test(NAME lightValues COMMAND lightValues)
add_dependencies(build_all lightValues)

add_subdirectory(lightLayout)
add_test(NAME lightLayout COMMAND lightLayout)
add_dependencies(build_all lightLayout)

add_subdirectory(lightingSpace)
add_test(NAME lightingSpace COMMAND lightingSpace)
add_dependencies(build_all lightingSpace)

add_subdirectory(lightUnits)
add_test(NAME lightUnits COMMAND lightUnits)
add_dependencies(build_all lightUnits)

add_subdirectory(lightShading)
add_test(NAME lightShading COMMAND lightShading)
add_dependencies(build_all lightShading)

add_subdirectory(shadowBias)
add_test(NAME shadowBias COMMAND shadowBias)
add_dependencies(build_all shadowBias)

add_subdirectory(rayCone)
add_test(NAME rayCone COMMAND rayCone)
add_dependencies(build_all rayCone)

add_subdirectory(refraction)
add_test(NAME refraction COMMAND refraction)
add_dependencies(build_all refraction)

add_subdirectory(rayQueryShading)
add_test(NAME rayQueryShading COMMAND rayQueryShading)
add_dependencies(build_all rayQueryShading)

add_subdirectory(rayRecursion)
add_test(NAME rayRecursion COMMAND rayRecursion)
add_dependencies(build_all rayRecursion)

add_subdirectory(shadowFilter)
add_test(NAME shadowFilter COMMAND shadowFilter)
add_dependencies(build_all shadowFilter)

add_subdirectory(pickRequests)
add_test(NAME pickRequests COMMAND pickRequests)
add_dependencies(build_all pickRequests)

add_subdirectory(staticShadowSet)
add_test(NAME staticShadowSet COMMAND staticShadowSet)
add_dependencies(build_all staticShadowSet)

add_subdirectory(blasRefits)
add_test(NAME blasRefits COMMAND blasRefits)
add_dependencies(build_all blasRefits)

add_subdirectory(poseTurns)
add_test(NAME poseTurns COMMAND poseTurns)
add_dependencies(build_all poseTurns)

add_subdirectory(rigVisibility)
add_test(NAME rigVisibility COMMAND rigVisibility)
add_dependencies(build_all rigVisibility)

add_subdirectory(sceneMembership)
add_test(NAME sceneMembership COMMAND sceneMembership)
add_dependencies(build_all sceneMembership)

add_subdirectory(texture3DSize)
add_test(NAME texture3DSize COMMAND texture3DSize)
add_dependencies(build_all texture3DSize)

add_subdirectory(pipelineParameters)
add_test(NAME pipelineParameters COMMAND pipelineParameters)
add_dependencies(build_all pipelineParameters)

add_subdirectory(objectSubmission)
add_test(NAME objectSubmission COMMAND objectSubmission)
add_dependencies(build_all objectSubmission)

add_subdirectory(slotBlocks)
add_test(NAME slotBlocks COMMAND slotBlocks)
add_dependencies(build_all slotBlocks)

add_subdirectory(slotChanges)
add_test(NAME slotChanges COMMAND slotChanges)
add_dependencies(build_all slotChanges)

add_subdirectory(pipelineTypeNames)
add_test(NAME pipelineTypeNames COMMAND pipelineTypeNames)
add_dependencies(build_all pipelineTypeNames)

add_subdirectory(computeDispatch)
add_test(NAME computeDispatch COMMAND computeDispatch)
add_dependencies(build_all computeDispatch)

add_subdirectory(textureScroll)
add_test(NAME textureScroll COMMAND textureScroll)
add_dependencies(build_all textureScroll)

add_subdirectory(textureSlots)
add_test(NAME textureSlots COMMAND textureSlots)
add_dependencies(build_all textureSlots)

add_subdirectory(tracedChanges)
add_test(NAME tracedChanges COMMAND tracedChanges)
add_dependencies(build_all tracedChanges)

add_subdirectory(shutdownRegistry)
add_test(NAME shutdownRegistry COMMAND shutdownRegistry)
add_dependencies(build_all shutdownRegistry)

add_subdirectory(uploadSchedule)
add_test(NAME uploadSchedule COMMAND uploadSchedule)
add_dependencies(build_all uploadSchedule)

add_subdirectory(memoryBudget)
add_test(NAME memoryBudget COMMAND memoryBudget)
add_dependencies(build_all memoryBudget)

add_subdirectory(memorySuballocator)
add_test(NAME memorySuballocator COMMAND memorySuballocator)
add_dependencies(build_all memorySuballocator)

add_subdirectory(memoryTypes)
add_test(NAME memoryTypes COMMAND memoryTypes)
add_dependencies(build_all memoryTypes)

add_subdirectory(skyModel)
add_test(NAME skyModel COMMAND skyModel)
add_dependencies(build_all skyModel)

add_subdirectory(smokeCapacity)
add_test(NAME smokeCapacity COMMAND smokeCapacity)
add_dependencies(build_all smokeCapacity)

add_subdirectory(smokeMotion)
add_test(NAME smokeMotion COMMAND smokeMotion)
add_dependencies(build_all smokeMotion)

add_subdirectory(surfaceExtraction)
add_test(NAME surfaceExtraction COMMAND surfaceExtraction)
add_dependencies(build_all surfaceExtraction)

add_subdirectory(volumeMaterials)
add_test(NAME volumeMaterials COMMAND volumeMaterials)
add_dependencies(build_all volumeMaterials)

# vcpkg.json must pin what External.cmake fetches; a script check, so no executable and no build_all entry
add_test(NAME vcpkgPins
  COMMAND ${CMAKE_COMMAND} -DVKE_REPO_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/.. -P ${CMAKE_CURRENT_SOURCE_DIR}/vcpkgPins/CheckPins.cmake)

add_subdirectory(utf8)
add_test(NAME utf8 COMMAND utf8)
# The MSVC AddressSanitizer runtime is a DLL beside the compiler
if (MSVC AND VKE_HAS_ADDRESS_SANITIZER)
  get_filename_component(compilerDir "${CMAKE_CXX_COMPILER}" DIRECTORY)
  set_tests_properties(utf8 PROPERTIES ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${compilerDir}")
endif()
add_dependencies(build_all utf8)

add_subdirectory(fontSelection)
add_test(NAME fontSelection COMMAND fontSelection)
add_dependencies(build_all fontSelection)

add_subdirectory(renderResolution)
add_test(NAME renderResolution COMMAND renderResolution)
add_dependencies(build_all renderResolution)

add_subdirectory(viewRules)
add_test(NAME viewRules COMMAND viewRules)
add_dependencies(build_all viewRules)

add_subdirectory(tracedSummary)
add_test(NAME tracedSummary COMMAND tracedSummary)
add_dependencies(build_all tracedSummary)

add_subdirectory(viewMasks)
add_test(NAME viewMasks COMMAND viewMasks)
add_dependencies(build_all viewMasks)

add_subdirectory(volumeLoading)
add_test(NAME volumeLoading COMMAND volumeLoading)
add_dependencies(build_all volumeLoading)

add_subdirectory(volumeScheduling)
add_test(NAME volumeScheduling COMMAND volumeScheduling)
add_dependencies(build_all volumeScheduling)
