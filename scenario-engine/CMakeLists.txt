cmake_minimum_required(VERSION 3.22)
project(terravision_scenario LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(TV_WITH_VULKAN "Build the headless Vulkan renderer" ON)
option(TV_WITH_GDAL "GeoTIFF terrain loading via GDAL" ON)
option(TV_BUILD_SERVER "Build the HTTP scenario service" ON)
option(TV_BUILD_TESTS "Build unit tests" ON)

find_package(nlohmann_json REQUIRED)
find_package(glm REQUIRED)

# ---------------------------------------------------------------- engine (physics, cost, scenes)
add_library(tv_scenario
  src/road.cpp
  src/physics.cpp
  src/cost.cpp
  src/scene.cpp
  src/route.cpp
  src/route_json.cpp
  src/scenario_json.cpp
  src/dataset.cpp)
target_include_directories(tv_scenario PUBLIC include)
target_link_libraries(tv_scenario PUBLIC nlohmann_json::nlohmann_json glm::glm)
target_compile_options(tv_scenario PRIVATE -Wall -Wextra)

if(TV_WITH_GDAL)
  find_package(GDAL)
  if(GDAL_FOUND)
    target_link_libraries(tv_scenario PRIVATE GDAL::GDAL)
    target_compile_definitions(tv_scenario PRIVATE TV_WITH_GDAL)
  else()
    message(WARNING "GDAL not found: GeoTIFF terrain loading disabled")
  endif()
endif()

# ---------------------------------------------------------------- renderer
if(TV_WITH_VULKAN)
  find_package(Vulkan REQUIRED)
  find_program(GLSLC glslc REQUIRED)
  set(SHADER_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/render/shaders)
  set(GEN ${CMAKE_CURRENT_BINARY_DIR}/gen)
  file(MAKE_DIRECTORY ${GEN})
  set(SPV_HEADERS)
  foreach(stage scene.vert scene.frag)
    string(REPLACE "." "_" sym ${stage})
    set(spv ${GEN}/${stage}.spv)
    set(hdr ${GEN}/${sym}.h)
    add_custom_command(
      OUTPUT ${hdr}
      COMMAND ${GLSLC} -O --target-env=vulkan1.1 ${SHADER_DIR}/${stage} -o ${spv}
      COMMAND ${CMAKE_COMMAND} -DIN=${spv} -DOUT=${hdr} -DSYM=${sym} -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
      DEPENDS ${SHADER_DIR}/${stage} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
      COMMENT "Compiling shader ${stage}")
    list(APPEND SPV_HEADERS ${hdr})
  endforeach()
  add_custom_target(tv_shaders DEPENDS ${SPV_HEADERS})

  add_library(tv_render
    src/render/mesh_builder.cpp
    src/render/vk_renderer.cpp
    src/render/director.cpp)
  add_dependencies(tv_render tv_shaders)
  target_include_directories(tv_render PUBLIC include PRIVATE ${GEN})
  target_link_libraries(tv_render PUBLIC tv_scenario Vulkan::Vulkan)
  # -Wno-missing-field-initializers: VkXxxInfo info{VK_STRUCTURE_TYPE_...} is the idiomatic zero-init.
  target_compile_options(tv_render PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
endif()

# ---------------------------------------------------------------- tools
add_executable(tv-scenario apps/tv_scenario.cpp)
target_link_libraries(tv-scenario PRIVATE tv_scenario)
if(TV_WITH_VULKAN)
  target_link_libraries(tv-scenario PRIVATE tv_render)
  target_compile_definitions(tv-scenario PRIVATE TV_WITH_VULKAN)
endif()

if(TV_BUILD_SERVER AND TV_WITH_VULKAN)
  find_path(HTTPLIB_INCLUDE httplib.h REQUIRED)
  # Debian/Ubuntu build cpp-httplib as a shared library; upstream is header-only. Link it if present.
  find_library(HTTPLIB_LIB cpp-httplib)
  find_package(Threads REQUIRED)
  add_executable(tv-scenario-server apps/server.cpp)
  target_include_directories(tv-scenario-server PRIVATE ${HTTPLIB_INCLUDE})
  target_link_libraries(tv-scenario-server PRIVATE tv_render Threads::Threads)
  if(HTTPLIB_LIB)
    target_link_libraries(tv-scenario-server PRIVATE ${HTTPLIB_LIB})
    target_compile_definitions(tv-scenario-server PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT CPPHTTPLIB_ZLIB_SUPPORT CPPHTTPLIB_BROTLI_SUPPORT)
  endif()
endif()

if(TV_BUILD_TESTS)
  enable_testing()
  find_package(GTest REQUIRED)
  add_executable(tv_scenario_tests tests/test_physics.cpp tests/test_cost.cpp tests/test_route.cpp)
  target_link_libraries(tv_scenario_tests PRIVATE tv_scenario GTest::gtest_main)
  include(GoogleTest)
  gtest_discover_tests(tv_scenario_tests)
  if(TARGET tv_render)
    add_executable(tv_render_tests tests/test_render.cpp)
    target_link_libraries(tv_render_tests PRIVATE tv_render GTest::gtest_main)
    gtest_discover_tests(tv_render_tests DISCOVERY_TIMEOUT 60)
  endif()
endif()
