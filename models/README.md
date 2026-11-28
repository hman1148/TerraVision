# Models

Model files are not committed. Put them here; docker-compose mounts this folder at `/models`.

```bash
pip install ultralytics
yolo export model=yolo11s.pt format=onnx imgsz=640 opset=17 simplify=True   # -> yolo11s.onnx

# GPU: build a TensorRT engine ON THE TARGET GPU (engines are architecture-specific)
trtexec --onnx=yolo11s.onnx --saveEngine=yolo.engine --fp16
```

COCO-pretrained weights already detect cars, trucks, buses, motorcycles, bicycles, pedestrians,
traffic lights, stop signs and animals. Road debris needs a fine-tuned model: train on labelled
dashcam frames, then pass the class list with `--labels labels.txt` (one name per line; `debris`
and `road debris` map to the DEBRIS class).
