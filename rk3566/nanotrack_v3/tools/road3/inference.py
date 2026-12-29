"""Reference for the split-head RKNN contract (host training evaluation only)."""
import cv2
import numpy as np

STRIDES = (8, 16, 32)


def preprocess(image, side):
    h, w = image.shape[:2]
    if h == w == side:
        return cv2.cvtColor(image, cv2.COLOR_BGR2RGB), (1., 0, 0, w, h)
    scale = min(side/w, side/h)
    nw, nh = max(1, int(w*scale+.5)), max(1, int(h*scale+.5))
    x, y = (side-nw)//2, (side-nh)//2
    rgb = np.full((side, side, 3), 114, np.uint8)
    rgb[y:y+nh, x:x+nw] = cv2.cvtColor(cv2.resize(image, (nw, nh)), cv2.COLOR_BGR2RGB)
    return rgb, (scale, x, y, w, h)


def tensor(rgb):
    return np.ascontiguousarray(rgb.transpose(2, 0, 1)[None], dtype=np.float32)/255.


def expected_outputs(side, classes, count=6):
    if side not in (416, 512, 640) or count not in (6, 9):
        raise ValueError("expected 416/512/640 and 6/9 outputs")
    result = {}
    for stride in STRIDES:
        grid = side//stride
        for name, channels in (("box", 64), ("class", classes), ("score_sum", 1))[:count//3]:
            result[f"{name}_s{stride}"] = (1, channels, grid, grid)
    return result


def decode(outputs, side, classes):
    """Return cx,cy,w,h and class probabilities in Detect's anchor order."""
    expected = list(expected_outputs(side, classes, len(outputs)).values())
    stride_outputs = len(outputs)//3
    all_boxes, all_scores = [], []
    for values, shape in zip(outputs, expected):
        if values.shape != shape or not np.isfinite(values).all():
            raise ValueError(f"invalid output map {values.shape}, expected {shape}")
    for index, stride in enumerate(STRIDES):
        grid = side//stride
        i = index*stride_outputs
        scores = outputs[i+1].reshape(classes, -1)
        if scores.min() < 0 or scores.max() > 1:
            raise ValueError("scores must be sigmoid probabilities")
        logits = outputs[i].reshape(4, 16, -1)
        exps = np.exp(logits-logits.max(1, keepdims=True))
        distances = (exps * np.arange(16, dtype=np.float32)[None, :, None]).sum(1) / exps.sum(1)
        yy, xx = np.mgrid[0:grid, 0:grid]
        anchor = np.stack((xx, yy)).reshape(2, -1).astype(np.float32)+.5
        lo, hi = anchor-distances[:2], anchor+distances[2:]
        all_boxes.append(np.concatenate(((lo+hi)*.5, hi-lo))*stride)
        all_scores.append(scores)
    return np.concatenate(all_boxes, 1).T, np.concatenate(all_scores, 1).T


def postprocess(boxes, scores, transform, threshold=.001, nms=.45):
    scale, x, y, w, h = transform
    cls = scores.argmax(1)
    conf = scores.max(1)
    keep = conf >= threshold
    b = boxes[keep]
    cls, conf = cls[keep], conf[keep]
    left = np.clip((b[:, :2] - b[:, 2:]*.5 - [x, y])/scale, [0, 0], [w, h])
    right = np.clip((b[:, :2] + b[:, 2:]*.5 - [x, y])/scale, [0, 0], [w, h])
    xywh = np.concatenate((left, right-left), 1)
    selected = []
    for c in np.unique(cls):
        indexes = np.where((cls == c) & (xywh[:, 2] > 0) & (xywh[:, 3] > 0))[0]
        if indexes.size:
            ids = cv2.dnn.NMSBoxes(xywh[indexes].tolist(), conf[indexes].tolist(), 0., nms)
            selected.extend(indexes[np.asarray(ids, dtype=int).reshape(-1)])
    selected.sort(key=lambda j: (-conf[j], j))
    return [[int(cls[j]), float(conf[j]), *left[j].tolist(), *right[j].tolist()] for j in selected]


class Onnx:
    def __init__(self, path, classes, threads=2):
        import onnxruntime as rt
        config = rt.SessionOptions()
        config.intra_op_num_threads = threads
        config.inter_op_num_threads = 1
        self.session = rt.InferenceSession(str(path), config, providers=["CPUExecutionProvider"])
        inputs = self.session.get_inputs()
        self.side = inputs[0].shape[-1]
        self.classes = classes
        if len(inputs) != 1 or inputs[0].shape != [1, 3, self.side, self.side]:
            raise ValueError("expected one fixed NCHW input")
        self.name = inputs[0].name
        outs = self.session.get_outputs()
        shapes = expected_outputs(self.side, classes, len(outs))
        if [tuple(o.shape) for o in outs] != list(shapes.values()):
            raise ValueError("unexpected split head")
        if classes == 3 and [o.name for o in outs] != list(shapes):
            raise ValueError("Road3 output order or names mismatch")

    def predict(self, image):
        rgb, tr = preprocess(image, self.side)
        result = self.session.run(None, {self.name: tensor(rgb)})
        return postprocess(*decode(result, self.side, self.classes), tr)
