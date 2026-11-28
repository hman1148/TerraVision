# Scenario engine + headless Vulkan renderer.
#   docker build -f scenario-engine/Dockerfile -t terravision-scenario .
# With an NVIDIA GPU (NVIDIA Container Toolkit), the driver's Vulkan ICD is exposed through
# NVIDIA_DRIVER_CAPABILITIES=graphics. Without a GPU it falls back to Mesa lavapipe (CPU) automatically,
# which works but renders a 10 s clip in minutes rather than seconds.
FROM ubuntu:24.04 AS build
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      cmake g++ make pkg-config libvulkan-dev glslc libglm-dev nlohmann-json3-dev libstb-dev \
      libcpp-httplib-dev libgdal-dev libgtest-dev mesa-vulkan-drivers \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY scenario-engine scenario-engine
RUN cmake -S scenario-engine -B build -DCMAKE_BUILD_TYPE=Release \
 && cmake --build build -j"$(nproc)" \
 && ./build/tv_scenario_tests

FROM ubuntu:24.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      libvulkan1 mesa-vulkan-drivers ffmpeg libcpp-httplib0.14t64 libgdal34t64 \
    && rm -rf /var/lib/apt/lists/*
COPY --from=build /src/build/tv-scenario /src/build/tv-scenario-server /usr/local/bin/
ENV NVIDIA_DRIVER_CAPABILITIES=graphics,compute,utility
VOLUME /renders
EXPOSE 8090
ENTRYPOINT ["/usr/local/bin/tv-scenario-server", "--listen", "0.0.0.0:8090", "--renders", "/renders"]
CMD ["--width", "1280", "--height", "720", "--prerender"]
