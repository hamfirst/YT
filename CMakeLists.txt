cmake_minimum_required(VERSION 4.3.1)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_LINKER_TYPE LLD)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES ON)
# ThreadSanitizer and AddressSanitizer can't be combined; YT_TSAN swaps one for the other.
# Use a separate build directory for it, e.g. cmake -B build-tsan -DYT_TSAN=ON
option(YT_TSAN "Build with ThreadSanitizer instead of AddressSanitizer" OFF)
if(YT_TSAN)
    set(YT_SANITIZER_FLAGS "-fsanitize=thread")
else()
    set(YT_SANITIZER_FLAGS "-fsanitize=address")
endif()

# No -fmodules here: CMake adds the module flags itself, and passing it manually breaks
# CMake's `import std` detection ("Only `libstdc++` is supported").
set(CMAKE_CXX_FLAGS "${YT_SANITIZER_FLAGS}")

# C++-only flags, restricted to CXX because GCC warns when they reach the C sources.
#   - C++26 contracts: checked (enforce) in Debug, skipped in optimized builds, matching how
#     assert() behaved under NDEBUG.
#   - Reflection (P2996).
add_compile_options(
    $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Release,RelWithDebInfo,MinSizeRel>>:-fcontract-evaluation-semantic=ignore>
    $<$<COMPILE_LANGUAGE:CXX>:-freflection>) #-Wno-interference-size -fexpansion-statements
set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_LIST_DIR}/vcpkg/scripts/buildsystems/vcpkg.cmake")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

project(YT LANGUAGES C CXX)

find_package(Threads)

find_package(Vulkan)
find_package(VulkanMemoryAllocator CONFIG REQUIRED)
find_package(unofficial-vulkan-memory-allocator-hpp CONFIG REQUIRED)
find_package(glslang CONFIG REQUIRED)
find_program(glslc_executable NAMES glslc HINTS Vulkan::glslc)
find_package(unofficial-spirv-reflect CONFIG REQUIRED)

find_package(Freetype CONFIG REQUIRED)
find_package(harfbuzz CONFIG REQUIRED)
find_package(ICU REQUIRED COMPONENTS uc i18n data)

find_package(concurrentqueue CONFIG REQUIRED)
find_package(readerwriterqueue CONFIG REQUIRED)
find_package(Microsoft.GSL CONFIG REQUIRED)
find_path(PLF_HIVE_INCLUDE_DIRS "plf_hive.h")
find_package(glm CONFIG REQUIRED)
find_package(Stb REQUIRED)

# Vulkan-Hpp ships a C++ named module (`vulkan`), compiled into each target once instead of every
# file re-parsing vulkan.hpp.
#
# VMA-Hpp also ships one (vk_mem_alloc.cppm), but it doesn't work with GCC 16: its vk::FlagTraits
# specializations (needed for `|` on vma flag bits) aren't reachable to importers. This is a GCC bug:
# https://gcc.gnu.org/bugzilla/show_bug.cgi?id=129364. So VMA-Hpp stays a textual header, in
# VMA_HPP_CXX_MODULE mode, where it does `import vulkan;` instead of including vulkan.hpp. Its
# implementation is compiled once in src/External/vma/VMA.cpp.
find_path(YT_VULKAN_MODULE_INCLUDE_DIR NAMES vulkan/vulkan.cppm REQUIRED)
set(YT_VENDOR_MODULE_SOURCES
        ${YT_VULKAN_MODULE_INCLUDE_DIR}/vulkan/vulkan.cppm
        ${YT_VULKAN_MODULE_INCLUDE_DIR}/vulkan/vulkan_video.cppm
)

# Configuration for the Vulkan module and VMA-Hpp. These must be target-wide: the modules are compiled
# separately, so a #define in a source file never reaches them.
set(YT_VULKAN_COMPILE_DEFINITIONS
        VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1
        VULKAN_HPP_CXX_MODULE_EXPERIMENTAL_WARNING=1   # silences the "module is experimental" warning
        VMA_HPP_CXX_MODULE=1                           # vk_mem_alloc.hpp imports `vulkan`
)

find_package(ECM CONFIG REQUIRED NO_MODULE)
list(INSERT CMAKE_MODULE_PATH 0 ${ECM_MODULE_PATH})

find_package(WaylandScanner REQUIRED)
find_package(WaylandProtocols REQUIRED)

enable_testing()

find_package(GTest CONFIG REQUIRED)

set(YT_CPP_SOURCES
        ${PROTO_CLIENT_SRC}

        src/Job/WaitImpl.h
        src/Job/WaitImpl.cpp

        src/External/stb/STBI.cpp
        src/External/vulkan/Vulkan.cpp
        src/External/vma/VMA.cpp
)

set(YT_MODULE_SOURCES
        src/Allocators/BitAllocator.ixx
        src/Allocators/BlockTable.ixx
        src/Allocators/FixedBlockAllocator.ixx
        src/Allocators/DeferredObjectPool.ixx
        src/Allocators/ObjectPool.ixx
        src/Allocators/ShelfAllocator2D.ixx

        src/Buffer/OwnedBuffer.ixx

        src/Delegate/Delegate.ixx

        src/Init/Init.ixx
        src/Init/InitImpl.cpp

        src/Job/BackgroundTaskManager.ixx
        src/Job/BackgroundTaskManagerImpl.cpp
        src/Job/BackgroundThreadQueue.ixx
        src/Job/BackgroundThreadQueueImpl.cpp
        src/Job/Coroutine.ixx
        src/Job/CoroutineImpl.cpp
        src/Job/CoroGate.ixx
        src/Job/CoroGateImpl.cpp
        src/Job/FileMapper.ixx
        src/Job/FileMapperImpl.cpp
        src/Job/JobManager.ixx
        src/Job/JobManagerImpl.cpp
        src/Job/JobTypes.ixx
        src/Job/MainThreadQueue.ixx
        src/Job/MainThreadQueueImpl.cpp
        src/Job/ThreadHelpers.ixx
        src/Job/ThreadHelpersImpl.cpp
        src/Job/Wait.ixx
        src/Job/WorkerThread.ixx

        src/Queues/LockingQueue.ixx
        src/Queues/LockingVector.ixx
        src/Queues/MultiProducerMultiConsumer.ixx
        src/Queues/MultiProducerSingleConsumer.ixx
        src/Queues/SingleProducerMultiConsumer.ixx
        src/Queues/SingleProducerSingleConsumer.ixx
        src/Queues/TimelineQueue.ixx
        src/Queues/WaitableQueue.ixx
        src/Queues/WakeSignal.ixx

        src/Render/CommandBufferRing.ixx
        src/Render/DeferredDelete.ixx
        src/Render/DeferredImageLoad.ixx
        src/Render/DeferredImageLoadImpl.cpp
        src/Render/DeferredImageLoadInternal.ixx
        src/Render/DeferredQuadShader.ixx
        src/Render/DeferredQuadShaderImpl.cpp
        src/Render/DeferredQuadShaderInternal.ixx
        src/Render/ImageDecode.ixx
        src/Render/ImageLoad.ixx
        src/Render/ImageLoad.cpp
        src/Render/Drawer.ixx
        src/Render/DrawerImpl.cpp
        src/Render/ImageBuffer.ixx
        src/Render/ImageReference.ixx
        src/Render/ImageReferenceImpl.cpp
        src/Render/InterruptThread.ixx
        src/Render/OpaqueBuffer.ixx
        src/Render/QuadRender.ixx
        src/Render/QuadRenderImpl.cpp
        src/Render/QuadShaderSource.ixx
        src/Render/RateLimiter.ixx
        src/Render/RenderManager.ixx
        src/Render/RenderManagerImpl.cpp
        src/Render/RenderReflect.ixx
        src/Render/RenderReflectImpl.cpp
        src/Render/RenderTypes.ixx
        src/Render/GPUTimeline.ixx
        src/Render/GPUTimelineImpl.cpp
        src/Render/PresentTracker.ixx
        src/Render/ShaderBuilder.ixx
        src/Render/StagingBuffer.ixx
        src/Render/StagingBufferAllocation.ixx
        src/Render/StagingBufferAllocationImpl.cpp
        src/Render/StagingBufferPool.ixx
        src/Render/StaticBuffer.ixx
        src/Render/StaticBufferReference.ixx
        src/Render/StaticBufferReferenceImpl.cpp
        src/Render/TransientBuffer.ixx
        src/Render/TransferWork.ixx
        src/Render/TransferWorkImpl.cpp
        src/Render/TransferHandoff.ixx
        src/Render/TransferHandoffImpl.cpp
        src/Render/TransferManager.ixx
        src/Render/TransferManagerImpl.cpp

        src/Font/FontTypes.ixx
        src/Font/FontReference.ixx
        src/Font/FontReferenceImpl.cpp
        src/Font/FontManager.ixx
        src/Font/FontManagerImpl.cpp
        src/Font/FontLoad.ixx
        src/Font/FontLoad.cpp
        src/Font/DeferredFontLoad.ixx
        src/Font/DeferredFontLoadImpl.cpp
        src/Font/DeferredFontLoadInternal.ixx

        src/Widget/Widget.ixx
        src/Widget/WidgetRegistry.ixx

        src/Window/Window.ixx
        src/Window/WindowImpl.cpp
        src/Window/WindowManager.ixx
        src/Window/WindowManagerImpl.cpp
        src/Window/WindowResource.ixx
        src/Window/WindowTable.ixx
        src/Window/WindowTypes.ixx

        src/Types.ixx
        src/YT.ixx
        src/YTImpl.cpp
)

set(YT_EXTERNAL_MODULE_SOURCES
        src/External/glm/GLM.ixx
        src/External/glslang/GLSLang.ixx
)

# Third-party code compiled as part of our targets: don't report its warnings.
set_source_files_properties(
        ${YT_VENDOR_MODULE_SOURCES}
        ${YT_EXTERNAL_MODULE_SOURCES}
        src/External/stb/STBI.cpp
        src/External/vulkan/Vulkan.cpp
        src/External/vma/VMA.cpp
        PROPERTIES COMPILE_OPTIONS "-w"
)

set(YT_LINK_LIBRARIES
        Microsoft.GSL::GSL
        concurrentqueue::concurrentqueue
        readerwriterqueue::readerwriterqueue
        wayland-client
        Freetype::Freetype
        harfbuzz::harfbuzz
        ICU::uc ICU::i18n ICU::data
        vulkan
        GPUOpen::VulkanMemoryAllocator
        unofficial::VulkanMemoryAllocator-Hpp::VulkanMemoryAllocator-Hpp
        glslang::SPIRV
        glslang::glslang-default-resource-limits
        unofficial::spirv-reflect
        glm::glm
)

function(add_yt_executable TARGET_NAME SOURCES)

    add_executable(${TARGET_NAME} ${SOURCES} ${YT_CPP_SOURCES})
    target_sources(${TARGET_NAME} PUBLIC FILE_SET CXX_MODULES FILES ${YT_MODULE_SOURCES} ${YT_EXTERNAL_MODULE_SOURCES})
    target_sources(${TARGET_NAME} PUBLIC FILE_SET yt_vendor_modules TYPE CXX_MODULES
            BASE_DIRS ${YT_VULKAN_MODULE_INCLUDE_DIR}
            FILES ${YT_VENDOR_MODULE_SOURCES})
    target_compile_definitions(${TARGET_NAME} PRIVATE ${YT_VULKAN_COMPILE_DEFINITIONS})

    # Warnings for our own C++ code. Set per target rather than in CMAKE_CXX_FLAGS so they don't reach
    # CMake's `import std` module build; third-party sources compiled into the target are silenced below.
    target_compile_options(${TARGET_NAME} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)

    ecm_add_wayland_client_protocol(${TARGET_NAME}
            PROTOCOL ${WaylandProtocols_DATADIR}/stable/xdg-shell/xdg-shell.xml
            BASENAME xdg-shell
    )

    target_include_directories(${TARGET_NAME} PRIVATE
            ${CMAKE_CURRENT_BINARY_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/src/External/wayland
            ${PLF_HIVE_INCLUDE_DIRS}
            ${Stb_INCLUDE_DIR}
    )

    target_link_libraries(${TARGET_NAME} PRIVATE
            ${YT_LINK_LIBRARIES}
            # Default C++26 contract-violation handler (static archive; an application-defined
            # handle_contract_violation still takes precedence).
            $<$<CXX_COMPILER_ID:GNU>:stdc++exp>
    )

    get_target_property(MY_SOURCES ${TARGET_NAME} SOURCES)
    message(STATUS "Source files for ${TARGET_NAME}: ${MY_SOURCES}")

endfunction()

include(GoogleTest)

# All unit tests build into one executable. The tests are partitions of the YT module (so they can
# reach non-exported internals), which means they must be compiled in the same target as the module
# sources; one shared target keeps that to a single extra engine build. gtest_discover_tests registers
# every TEST as its own CTest entry, run in its own process.
function(add_yt_test_executable TARGET_NAME SOURCES MODULES)
    add_yt_executable(${TARGET_NAME} "${SOURCES}")

    target_link_libraries(${TARGET_NAME} PRIVATE
            GTest::gtest
            GTest::gtest_main
    )

    target_sources(${TARGET_NAME} PUBLIC FILE_SET CXX_MODULES FILES ${MODULES})
    gtest_discover_tests(${TARGET_NAME}
            DISCOVERY_MODE PRE_TEST
            EXTRA_ARGS --gtest_break_on_failure
    )

endfunction()

add_yt_executable(YTTest
        main.cpp
)

set(SHADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
set(SPV_OUTPUT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bin")
file(MAKE_DIRECTORY ${SPV_OUTPUT_DIR})

file(GLOB_RECURSE SHADERS "${SHADER_DIR}/*.vert" "${SHADER_DIR}/*.frag")
foreach(SHADER_PATH ${SHADERS})
    message("-- Found shader " ${SHADER_PATH})
    get_filename_component(SHADER_NAME ${SHADER_PATH} NAME_WE)
    add_custom_command(
            OUTPUT ${SPV_OUTPUT_DIR}/${SHADER_NAME}.spv
            COMMAND ${glslc_executable} ${SHADER_PATH} -o ${SPV_OUTPUT_DIR}/${SHADER_NAME}.spv
            DEPENDS ${SHADER_PATH}
            VERBATIM
    )
    add_custom_target(${SHADER_NAME} DEPENDS ${SPV_OUTPUT_DIR}/${SHADER_NAME}.spv)
    set_source_files_properties(${SPV_OUTPUT_DIR}/${SHADER_NAME}.spv PROPERTIES HEADER_FILE_ONLY TRUE)

    add_dependencies(YTTest ${SHADER_NAME})
endforeach()

set(YT_TEST_MODULES
        tests/BitAllocatorTests.cpp
        tests/BlockTableTests.cpp
        tests/BufferTests.cpp
        tests/CoroutineTests.cpp
        tests/DeferredDeleteTests.cpp
        tests/DeferredObjectPoolTests.cpp
        tests/DelegateTests.cpp
        tests/FixedBlockAllocatorTests.cpp
        tests/FontTests.cpp
        tests/JobManagerTests.cpp
        tests/MultiProducerMultiConsumerTests.cpp
        tests/MultiProducerSingleConsumerTests.cpp
        tests/ObjectPoolTests.cpp
        tests/RateLimiterTests.cpp
        tests/ShelfAllocator2DTests.cpp
        tests/SingleProducerMultiConsumerTests.cpp
        tests/SingleProducerSingleConsumerTests.cpp
        tests/TimelineQueueTests.cpp
        tests/TransferHandoffTests.cpp
        tests/WidgetTests.cpp
        tests/WorkerTests.cpp
)

# Run everything:            ctest --test-dir <build>
# Skip the job stress tests: ctest --test-dir <build> -E Stress
add_yt_test_executable(YTUnitTests tests/Empty.cpp "${YT_TEST_MODULES}")
