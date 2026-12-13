"""Entry point for the Smart Trash Bin Python YOLO Vision service."""

from __future__ import annotations

import argparse
import json
import logging
import queue
import signal
import sys
import time
from pathlib import Path
from typing import Any

import cv2

from mqtt_runtime import MqttRuntime
from trash_classifier import ClassificationResult, TrashClassifier

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s [%(levelname)s] %(name)s: %(message)s",
)
logger = logging.getLogger("smart_trash_vision")


def load_config(config_path: Path) -> dict[str, Any]:
    with config_path.open("r", encoding="utf-8") as fh:
        return json.load(fh)


def overlay_banner(frame, text: str, color: tuple[int, int, int]) -> None:
    cv2.rectangle(frame, (0, 0), (frame.shape[1], 42), (24, 24, 28), -1)
    cv2.putText(
        frame,
        text,
        (12, 28),
        cv2.FONT_HERSHEY_SIMPLEX,
        0.65,
        color,
        2,
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Smart Trash Bin YOLO Vision Runner")
    parser.add_argument(
        "--config",
        type=Path,
        default=Path(__file__).with_name("config.json"),
        help="Path to config.json",
    )
    parser.add_argument(
        "--no-preview",
        action="store_true",
        help="Disable OpenCV preview window (headless mode)",
    )
    args = parser.parse_args()

    config = load_config(args.config)
    mqtt_cfg = config.get("mqtt", {})
    cam_cfg = config.get("camera", {})
    yolo_cfg = config.get("yolo", {})

    show_preview = bool(cam_cfg.get("show_preview", True)) and not args.no_preview
    window_name = str(cam_cfg.get("window_name", "Smart Trash Bin - YOLO Vision"))

    classifier = TrashClassifier(cam_cfg, yolo_cfg)
    classifier.initialize()

    start_time = time.monotonic()
    last_scan_state: dict[str, Any] = {
        "last_label": "",
        "last_category": "",
        "last_confidence": 0.0,
    }

    def build_status() -> dict[str, Any]:
        return {
            "device": "python_yolo",
            "camera_ready": classifier.is_camera_ready,
            "model": yolo_cfg.get("model_path", "yolov8n.pt"),
            "last_label": last_scan_state["last_label"],
            "last_category": last_scan_state["last_category"],
            "last_confidence": last_scan_state["last_confidence"],
            "uptime_s": int(time.monotonic() - start_time),
        }

    mqtt_runtime = MqttRuntime(mqtt_cfg, status_provider=build_status)
    mqtt_runtime.start()

    running = True

    def handle_signal(signum: int, _frame: Any) -> None:
        nonlocal running
        logger.info("Signal %d received, shutting down...", signum)
        running = False

    signal.signal(signal.SIGINT, handle_signal)
    signal.signal(signal.SIGTERM, handle_signal)

    last_overlay_text = "STANDBY - Waiting scan trigger (press 's' to test, 'q' to quit)"
    last_overlay_color = (0, 215, 255)
    overlay_until = 0.0

    try:
        while running:
            # 1. Check incoming MQTT scan requests
            pending_req: dict[str, Any] | None = None
            try:
                pending_req = mqtt_runtime.scan_queue.get_nowait()
            except queue.Empty:
                pass

            # 2. Show live preview & check optional keyboard shortcuts
            if show_preview:
                live_frame = classifier.read_fresh_frame(flush=False)
                if live_frame is not None:
                    now_ts = time.monotonic()
                    if now_ts < overlay_until:
                        overlay_banner(live_frame, last_overlay_text, last_overlay_color)
                    else:
                        mqtt_label = "MQTT:OK" if mqtt_runtime.is_connected else "MQTT:WAIT"
                        overlay_banner(
                            live_frame,
                            f"{mqtt_label} | STANDBY ('s' test scan, 'q' quit)",
                            (0, 215, 255),
                        )
                    cv2.imshow(window_name, live_frame)

                key = cv2.waitKey(20) & 0xFF
                if key == ord("q"):
                    running = False
                    continue
                if key == ord("s") and pending_req is None:
                    pending_req = {
                        "event": "manual_key_scan",
                        "request_id": f"local_{int(time.time() * 1000)}",
                    }
            else:
                time.sleep(0.05)

            # 3. Execute YOLO classification when triggered
            if pending_req is not None:
                request_id = str(pending_req.get("request_id", ""))
                logger.info("Running YOLO trash scan for request_id=%s", request_id)

                result: ClassificationResult = classifier.scan_trash(
                    flush_before_first=not show_preview
                )

                if result.status == "ok":
                    last_scan_state["last_label"] = result.detected_label
                    last_scan_state["last_category"] = result.category
                    last_scan_state["last_confidence"] = round(result.confidence, 4)
                    last_overlay_text = (
                        f"DETECTED: {result.category} "
                        f"[{result.detected_label} {result.confidence:.0%}]"
                    )
                    last_overlay_color = (
                        (46, 204, 113) if result.category == "ORGANIK" else (255, 180, 50)
                    )
                else:
                    last_overlay_text = "NO TRASH RECOGNIZED - Try again"
                    last_overlay_color = (0, 80, 255)

                overlay_until = time.monotonic() + 3.5

                if show_preview and result.annotated_frame is not None:
                    overlay_banner(result.annotated_frame, last_overlay_text, last_overlay_color)
                    cv2.imshow(window_name, result.annotated_frame)
                    cv2.waitKey(1)

                mqtt_runtime.publish_scan_result(
                    request_id=request_id,
                    status=result.status,
                    category=result.category,
                    detected_label=result.detected_label,
                    confidence=result.confidence,
                )

    finally:
        mqtt_runtime.stop()
        classifier.release()
        if show_preview:
            cv2.destroyAllWindows()

    return 0


if __name__ == "__main__":
    sys.exit(main())
