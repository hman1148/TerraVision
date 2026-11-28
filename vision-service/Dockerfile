# GPU image: CUDA + TensorRT from NVIDIA's base, OpenCV/gRPC from Ubuntu packages.
# Build:  docker build -f vision-service/Dockerfile -t terravision-vision:gpu .
# Engines are GPU-architecture specific: build the .engine with trtexec on the target GPU
# (see README), or pass an .onnx model to use the OpenCV DNN backend instead.
ARG TRT_IMAGE=nvcr.io/nvidia/tensorrt:24.08-py3
FROM ${TRT_IMAGE} AS build
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      cmake g++ pkg-config libopencv-dev libprotobuf-dev protobuf-compiler \
      libgrpc++-dev protobuf-compiler-grpc libgtest-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY proto proto
COPY vision-service vision-service
RUN cmake -S vision-service -B build -DCMAKE_BUILD_TYPE=Release \
      -DTV_WITH_CUDA=ON -DTV_WITH_TENSORRT=ON -DTV_BUILD_TESTS=ON \
      -DCMAKE_CUDA_ARCHITECTURES="75;80;86;89" \
 && cmake --build build -j"$(nproc)" \
 && ./build/tv_vision_tests

FROM ${TRT_IMAGE}
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      libopencv-core4.5d libopencv-imgproc4.5d libopencv-imgcodecs4.5d libopencv-dnn4.5d \
      libgrpc++1 libprotobuf23 \
    && rm -rf /var/lib/apt/lists/*
COPY --from=build /src/build/terravision-vision /usr/local/bin/terravision-vision
EXPOSE 50051
ENV TV_LISTEN=0.0.0.0:50051 TV_MODEL=/models/yolo.engine TV_POOL=2
ENTRYPOINT ["/usr/local/bin/terravision-vision"]
