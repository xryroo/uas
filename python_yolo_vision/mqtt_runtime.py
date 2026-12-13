"""MQTT runtime wrapper for the Python YOLO Smart Trash Vision service."""

from __future__ import annotations

import json
import logging
import queue
import threading
import time
from typing import Any

import paho.mqtt.client as mqtt

logger = logging.getLogger(__name__)


class MqttRuntime:
    """Manages Paho-MQTT connection, LWT, heartbeat, scan triggers, and results."""

    def __init__(self, mqtt_config: dict[str, Any], status_provider: callable) -> None:
        self.host: str = mqtt_config.get("host", "127.0.0.1")
        self.port: int = int(mqtt_config.get("port", 1883))
        self.username: str = mqtt_config.get("username", "")
        self.password: str = mqtt_config.get("password", "")
        self.client_id: str = mqtt_config.get("client_id", "python_yolo_smart_trash")
        self.topic_prefix: str = mqtt_config.get("topic_prefix", "smart_trash").strip("/")
        self.keepalive_sec: int = int(mqtt_config.get("keepalive_sec", 15))
        self.heartbeat_interval_sec: float = float(mqtt_config.get("heartbeat_interval_sec", 5.0))

        self.topic_availability = f"{self.topic_prefix}/availability/python"
        self.topic_status = f"{self.topic_prefix}/python/status"
        self.topic_scan_request = f"{self.topic_prefix}/scan/request"
        self.topic_scan_result = f"{self.topic_prefix}/scan/result"

        self._status_provider = status_provider
        self._scan_queue: queue.Queue[dict[str, Any]] = queue.Queue()
        self._connected = threading.Event()
        self._stop_event = threading.Event()
        self._heartbeat_thread: threading.Thread | None = None

        if hasattr(mqtt, "CallbackAPIVersion"):
            self._client = mqtt.Client(
                callback_api_version=mqtt.CallbackAPIVersion.VERSION2,
                client_id=self.client_id,
            )
        else:
            self._client = mqtt.Client(client_id=self.client_id)

        if self.username:
            self._client.username_pw_set(self.username, self.password)

        # Configure LWT before connecting so broker marks python offline on unexpected drop
        self._client.will_set(
            topic=self.topic_availability,
            payload="offline",
            qos=1,
            retain=True,
        )
        self._client.reconnect_delay_set(min_delay=1, max_delay=10)

        self._client.on_connect = self._on_connect
        self._client.on_disconnect = self._on_disconnect
        self._client.on_message = self._on_message

    @property
    def scan_queue(self) -> queue.Queue[dict[str, Any]]:
        return self._scan_queue

    @property
    def is_connected(self) -> bool:
        return self._connected.is_set()

    def start(self) -> None:
        """Connect asynchronously and start the MQTT network loop & heartbeat thread."""
        logger.info("Connecting to MQTT broker at %s:%d ...", self.host, self.port)
        self._client.connect_async(self.host, self.port, keepalive=self.keepalive_sec)
        self._client.loop_start()

        self._stop_event.clear()
        self._heartbeat_thread = threading.Thread(
            target=self._heartbeat_loop,
            name="mqtt-heartbeat",
            daemon=True,
        )
        self._heartbeat_thread.start()

    def stop(self) -> None:
        """Publish offline status cleanly and stop the MQTT client."""
        self._stop_event.set()
        if self._connected.is_set():
            try:
                self._client.publish(self.topic_availability, "offline", qos=1, retain=True)
                self.publish_status(online=False)
                time.sleep(0.1)
            except Exception as exc:
                logger.warning("Failed to publish offline status during shutdown: %s", exc)
        self._client.loop_stop()
        self._client.disconnect()
        logger.info("MQTT client stopped.")

    def _on_connect(self, client: mqtt.Client, userdata: Any, flags: Any, reason_code: Any, properties: Any = None) -> None:
        rc_val = getattr(reason_code, "value", reason_code)
        if rc_val != 0:
            logger.error("MQTT connection failed with code: %s", reason_code)
            return

        logger.info("Connected to MQTT broker. Subscribing to %s", self.topic_scan_request)
        self._connected.set()
        client.publish(self.topic_availability, "online", qos=1, retain=True)
        client.subscribe(self.topic_scan_request, qos=1)
        self.publish_status(online=True)

    def _on_disconnect(self, client: mqtt.Client, userdata: Any, *args: Any) -> None:
        self._connected.clear()
        logger.warning("Disconnected from MQTT broker (args=%s). Auto-reconnect active.", args)

    def _on_message(self, client: mqtt.Client, userdata: Any, msg: mqtt.MQTTMessage) -> None:
        if msg.topic != self.topic_scan_request:
            return

        raw_payload = msg.payload.decode("utf-8", errors="replace").strip()
        try:
            payload = json.loads(raw_payload) if raw_payload else {}
        except json.JSONDecodeError:
            logger.warning("Invalid JSON on %s: %s", msg.topic, raw_payload)
            return

        if not isinstance(payload, dict):
            payload = {"event": "scan_request"}

        logger.info("Received scan request: %s", payload)
        self._scan_queue.put(payload)

    def _heartbeat_loop(self) -> None:
        while not self._stop_event.wait(self.heartbeat_interval_sec):
            if self._connected.is_set():
                self.publish_status(online=True)

    def publish_status(self, online: bool = True) -> None:
        """Publish Python YOLO service heartbeat JSON to python/status."""
        if not self._connected.is_set() and online:
            return
        status_payload = self._status_provider()
        status_payload["status"] = "online" if online else "offline"
        self._client.publish(
            self.topic_status,
            json.dumps(status_payload),
            qos=0,
            retain=True,
        )

    def publish_scan_result(
        self,
        request_id: str,
        status: str,
        category: str,
        detected_label: str,
        confidence: float,
    ) -> None:
        """Publish YOLO classification result back to ESP32 and Node-RED."""
        payload = {
            "request_id": request_id,
            "status": status,
            "category": category,
            "detected_label": detected_label,
            "confidence": round(float(confidence), 4),
            "source": "yolo",
        }
        info = self._client.publish(
            self.topic_scan_result,
            json.dumps(payload),
            qos=1,
            retain=False,
        )
        logger.info("Published scan result (mid=%s): %s", info.mid, payload)
        self.publish_status(online=True)
