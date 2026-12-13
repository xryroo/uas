"""OpenCV camera capture and Ultralytics YOLO trash classifier."""

from __future__ import annotations

import logging
import time
from dataclasses import dataclass
from typing import Any

import cv2
import numpy as np
from ultralytics import YOLO

logger = logging.getLogger(__name__)


@dataclass
class ClassificationResult:
    """Result of running YOLO inference on a camera frame."""

    status: str  # "ok" or "unknown"
    category: str  # "ORGANIK", "ANORGANIK", or "UNKNOWN"
    detected_label: str
    confidence: float
    bbox: tuple[int, int, int, int] | None = None
    annotated_frame: np.ndarray | None = None


class TrashClassifier:
    """Captures camera frames and classifies trash into ORGANIK or ANORGANIK."""

    def __init__(self, camera_cfg: dict[str, Any], yolo_cfg: dict[str, Any]) -> None:
        self.camera_index: int = int(camera_cfg.get("index", 0))
        self.width: int = int(camera_cfg.get("width", 640))
        self.height: int = int(camera_cfg.get("height", 480))
        self.flush_frames: int = int(camera_cfg.get("flush_frames", 4))

        self.model_path: str = yolo_cfg.get("model_path", "yolov8n.pt")
        self.conf_threshold: float = float(yolo_cfg.get("confidence_threshold", 0.35))
        self.scan_attempts: int = int(yolo_cfg.get("scan_attempts", 5))
        self.scan_attempt_delay_sec: float = float(yolo_cfg.get("scan_attempt_delay_sec", 0.15))

        self.ignored_classes: set[str] = {
            str(lbl).strip().lower() for lbl in yolo_cfg.get("ignored_classes", [])
        }
        self.label_to_category: dict[str, str] = {}
        raw_mapping: dict[str, list[str]] = yolo_cfg.get("class_mapping", {})
        for category, labels in raw_mapping.items():
            norm_cat = str(category).strip().upper()
            for lbl in labels:
                self.label_to_category[str(lbl).strip().lower()] = norm_cat

        self._cap: cv2.VideoCapture | None = None
        self._model: YOLO | None = None

    @property
    def is_camera_ready(self) -> bool:
        return self._cap is not None and self._cap.isOpened()

    def initialize(self) -> None:
        """Load the YOLO model and open the webcam."""
        logger.info("Loading YOLO model: %s", self.model_path)
        self._model = YOLO(self.model_path)

        logger.info("Opening camera index %d (%dx%d)...", self.camera_index, self.width, self.height)
        self._cap = cv2.VideoCapture(self.camera_index)
        if not self._cap.isOpened():
            raise RuntimeError(f"Unable to open camera index {self.camera_index}")

        self._cap.set(cv2.CAP_PROP_FRAME_WIDTH, self.width)
        self._cap.set(cv2.CAP_PROP_FRAME_HEIGHT, self.height)

        # Warm up camera sensor with a few initial reads
        for _ in range(3):
            self._cap.read()

        logger.info("Camera and YOLO model ready.")

    def release(self) -> None:
        """Release camera resources."""
        if self._cap is not None:
            self._cap.release()
            self._cap = None

    def read_fresh_frame(self, flush: bool = False) -> np.ndarray | None:
        """Read a frame from the camera, optionally flushing buffered stale frames."""
        if not self.is_camera_ready:
            return None

        if flush:
            for _ in range(self.flush_frames):
                self._cap.grab()

        ok, frame = self._cap.read()
        if not ok or frame is None:
            return None
        return frame

    def classify_frame(self, frame: np.ndarray) -> ClassificationResult:
        """Run YOLO inference on a single BGR frame and map to ORGANIK/ANORGANIK."""
        if self._model is None:
            raise RuntimeError("YOLO model not initialized")

        results = self._model.predict(
            source=frame,
            conf=self.conf_threshold,
            verbose=False,
        )

        best_candidate: tuple[float, str, str, tuple[int, int, int, int]] | None = None
        annotated = frame.copy()

        for res in results:
            names = res.names
            if res.boxes is None:
                continue

            for box in res.boxes:
                cls_id = int(box.cls[0].item())
                conf = float(box.conf[0].item())
                raw_label = str(names.get(cls_id, str(cls_id))).strip().lower()

                if raw_label in self.ignored_classes:
                    continue

                category = self.label_to_category.get(raw_label)
                if category not in ("ORGANIK", "ANORGANIK"):
                    continue

                x1, y1, x2, y2 = (int(v) for v in box.xyxy[0].tolist())

                # Draw every valid trash candidate on preview frame
                color = (46, 204, 113) if category == "ORGANIK" else (52, 152, 219)
                cv2.rectangle(annotated, (x1, y1), (x2, y2), color, 2)
                cv2.putText(
                    annotated,
                    f"{category}: {raw_label} ({conf:.2f})",
                    (x1, max(24, y1 - 8)),
                    cv2.FONT_HERSHEY_SIMPLEX,
                    0.6,
                    color,
                    2,
                )

                if best_candidate is None or conf > best_candidate[0]:
                    best_candidate = (conf, category, raw_label, (x1, y1, x2, y2))

        if best_candidate is None:
            return ClassificationResult(
                status="unknown",
                category="UNKNOWN",
                detected_label="",
                confidence=0.0,
                bbox=None,
                annotated_frame=annotated,
            )

        best_conf, best_cat, best_label, best_bbox = best_candidate
        return ClassificationResult(
            status="ok",
            category=best_cat,
            detected_label=best_label,
            confidence=best_conf,
            bbox=best_bbox,
            annotated_frame=annotated,
        )

    def scan_trash(self, flush_before_first: bool = True) -> ClassificationResult:
        """Capture fresh frame(s) and retry briefly until a mapped trash item is found."""
        last_result = ClassificationResult(
            status="unknown",
            category="UNKNOWN",
            detected_label="",
            confidence=0.0,
        )

        for attempt in range(max(1, self.scan_attempts)):
            frame = self.read_fresh_frame(flush=(flush_before_first and attempt == 0))
            if frame is None:
                logger.warning("Failed to capture frame on attempt %d", attempt + 1)
                time.sleep(self.scan_attempt_delay_sec)
                continue

            result = self.classify_frame(frame)
            last_result = result
            if result.status == "ok":
                return result

            if attempt < self.scan_attempts - 1:
                time.sleep(self.scan_attempt_delay_sec)

        return last_result
