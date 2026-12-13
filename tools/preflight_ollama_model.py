#!/usr/bin/env python3
"""Verify the local Llama conversation and Qwen3-VL perception models before R2 starts."""
from __future__ import annotations

import argparse
import base64
import json
import os
import re
import struct
import zlib
import subprocess
import sys
import time
import urllib.error
import urllib.request
from typing import Any

DEFAULT_API_BASE = "http://127.0.0.1:11434"
LOCAL_OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))
ALLOWED_API_BASES = {
    "http://127.0.0.1:11434",
    "http://127.0.0.1:11435",
}
MODEL = "llama3.1:8b"
VISION_MODEL = "qwen3-vl:4b-instruct-q4_K_M"
CAPACITY_EXIT = 75  # Both launchers use this for a smaller default-placement probe.


class CapacityError(RuntimeError):
    """The requested placement can be retried with a smaller model budget."""


def _reported_vram(item: dict[str, Any]) -> int | None:
    value = item.get("size_vram")
    return value if type(value) is int and value >= 0 else None

def _is_required_model(item: Any, model: str = MODEL) -> bool:
    """Match the requested Ollama model, not a similarly prefixed tag.

    Similarly prefixed tags must never establish availability or placement.
    """
    return isinstance(item, dict) and item.get("name") == model



def _runtime_decimal(raw: str) -> int:
    """Use the same decimal spelling accepted by C's complete strtol parse."""
    if re.fullmatch(r"[ \t\r\n\v\f]*[+-]?[0-9]+", raw) is None:
        raise ValueError("not a complete ASCII decimal")
    return int(raw, 10)


def _adaptive_context_tokens() -> int:
    """Mirror r2_ollama_context_tokens() when no explicit context is set."""
    gib = 1024 ** 3
    available = 0
    try:
        with open("/proc/meminfo", "r", encoding="ascii") as stream:
            for line in stream:
                if line.startswith("MemAvailable:"):
                    available = int(line.split()[1]) * 1024
                    break
    except (OSError, ValueError, IndexError):
        available = 0

    def read_uint(path: str, allow_max: bool = False) -> int | None:
        try:
            with open(path, "r", encoding="ascii") as stream:
                raw = stream.read().strip(" \t\r\n\v\f")
            if allow_max and raw == "max":
                return 0
            if re.fullmatch(r"[0-9]+", raw) is None:
                return None
            value = int(raw, 10)
            return value if value <= (1 << 64) - 1 else None
        except (OSError, ValueError):
            return None

    # A valid unlimited v2 limit ("max") also takes precedence over v1.
    # A known finite limit with unreadable usage means headroom is unknown.
    cgroup_max = read_uint("/sys/fs/cgroup/memory.max", allow_max=True)
    if cgroup_max is not None:
        if cgroup_max > 0:
            cgroup_used = read_uint("/sys/fs/cgroup/memory.current")
            cgroup_available = (
                max(1, cgroup_max - cgroup_used)
                if cgroup_used is not None and cgroup_used < cgroup_max
                else 1
            )
            available = min(available, cgroup_available) if available else cgroup_available
    else:
        v1_max = read_uint("/sys/fs/cgroup/memory/memory.limit_in_bytes")
        if v1_max is not None and 0 < v1_max < (1 << 60):
            v1_used = read_uint("/sys/fs/cgroup/memory/memory.usage_in_bytes")
            v1_available = (
                max(1, v1_max - v1_used)
                if v1_used is not None and v1_used < v1_max
                else 1
            )
            available = min(available, v1_available) if available else v1_available

    # This mirrors the core's context tiers, including its conservative
    # fallback when memory cannot be measured.
    return (16384 if available >= 8 * gib else
            12288 if available >= 5 * gib else
            8192 if available >= 3 * gib else
            4096 if available >= 2 * gib else
            2048 if available else 4096)


def _configured_api_base() -> str:
    """Return only an explicitly approved loopback Ollama endpoint."""
    base = os.environ.get("R2_OLLAMA_BASE_URL", DEFAULT_API_BASE)
    if base not in ALLOWED_API_BASES:
        raise ValueError(
            "R2_OLLAMA_BASE_URL must be http://127.0.0.1:11434 or "
            "http://127.0.0.1:11435"
        )
    return base


def _read_json(url: str, timeout: float, payload: dict[str, Any] | None = None) -> dict[str, Any]:
    data = None if payload is None else json.dumps(payload).encode("utf-8")
    request = urllib.request.Request(
        url,
        data=data,
        headers={"Content-Type": "application/json"} if data is not None else {},
        method="POST" if data is not None else "GET",
    )
    with LOCAL_OPENER.open(request, timeout=timeout) as response:
        result = json.load(response)
    if not isinstance(result, dict):
        raise ValueError("Ollama returned a non-object JSON response")
    return result


def _http_error_detail(exc: urllib.error.HTTPError) -> str:
    """Preserve Ollama's useful JSON error instead of reporting only HTTP 500."""
    try:
        raw = exc.read(4096).decode("utf-8", errors="replace").strip()
    except (OSError, ValueError):
        raw = ""
    if raw:
        try:
            payload = json.loads(raw)
        except json.JSONDecodeError:
            detail = raw
        else:
            detail = payload.get("error", raw) if isinstance(payload, dict) else raw
        # Keep terminal output useful without dumping an arbitrarily large server body.
        detail = str(detail).replace("\r", " ").replace("\n", " ").strip()
        if len(detail) > 1200:
            detail = detail[:1197] + "..."
        return f"HTTP {exc.code} {exc.reason}: {detail}"
    return f"HTTP {exc.code} {exc.reason} (Ollama returned no error body)"


def _report_inference_http_error(exc: urllib.error.HTTPError, failure: str) -> None:
    detail = _http_error_detail(exc)
    print(f"ERROR: {failure}: {detail}", file=sys.stderr)
    if exc.code in (500, 503, 507) and any(
        reason in detail.lower()
        for reason in ("out of memory", "requires more system memory",
                       "not enough memory", "insufficient memory")
    ):
        raise CapacityError(detail)


def _is_complete_assistant_turn(reply: dict[str, Any]) -> bool:
    """Match the core's non-streaming Ollama completion contract."""
    message = reply.get("message")
    return (
        isinstance(message, dict)
        and message.get("role") == "assistant"
        and reply.get("done") is True
        and reply.get("done_reason", "stop") == "stop"
    )


def _png_chunk(kind: bytes, payload: bytes) -> bytes:
    return (
        struct.pack(">I", len(payload))
        + kind
        + payload
        + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF)
    )


def _vision_probe_image_base64() -> str:
    """Build a camera-sized 640x480 known-color PNG using only the standard library."""
    width, height = 640, 480
    scanlines = bytearray()
    for y in range(height):
        scanlines.append(0)  # PNG filter: None
        for x in range(width):
            if 170 <= x < 470 and 90 <= y < 390:
                scanlines.extend((0, 0, 255, 255))  # solid blue square
            else:
                scanlines.extend((255, 255, 255, 255))  # white background
    png = (
        b"\x89PNG\r\n\x1a\n"
        + _png_chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
        + _png_chunk(b"IDAT", zlib.compress(bytes(scanlines), level=6))
        + _png_chunk(b"IEND", b"")
    )
    return base64.b64encode(png).decode("ascii")


def _preflight(wait_seconds: float = 0, timeout: float = 180, require_gpu_offload: bool = False) -> bool:
    """Check local model availability and one real, bounded inference."""
    try:
        api_base = _configured_api_base()
    except ValueError as exc:
        print(f"ERROR: Local Ollama/model preflight failed: {exc}", file=sys.stderr)
        return False

    deadline = time.monotonic() + max(0, wait_seconds)
    last_error: Exception | None = None
    while True:
        try:
            tags = _read_json(f"{api_base}/api/tags", timeout=min(4, max(1, timeout)))
            models = tags.get("models", [])
            if isinstance(models, list) and all(
                any(_is_required_model(item, required) for item in models)
                for required in (MODEL, VISION_MODEL)
            ):
                break
            last_error = RuntimeError(f"both local models are required: {MODEL}, {VISION_MODEL}")
        except (OSError, ValueError, urllib.error.URLError, TimeoutError) as exc:
            last_error = exc

        remaining = deadline - time.monotonic()
        if remaining <= 0:
            print(f"ERROR: Local Ollama/model preflight failed: {last_error}", file=sys.stderr)
            return False
        time.sleep(min(1, remaining))

    gpu_layers_raw = os.environ.get("R2_OLLAMA_NUM_GPU", "") or "0"
    try:
        gpu_layers = _runtime_decimal(gpu_layers_raw)
    except ValueError:
        print(f"ERROR: Invalid R2_OLLAMA_NUM_GPU={gpu_layers_raw!r}; use -1, 0, or a positive layer count.", file=sys.stderr)
        return False
    if gpu_layers < -1 or gpu_layers > 999:
        print("ERROR: R2_OLLAMA_NUM_GPU must be between -1 and 999.", file=sys.stderr)
        return False

    options: dict[str, Any] = {
        "temperature": 0.7,
        "top_p": 0.8,
        "top_k": 20,
        "min_p": 0.0,
        "presence_penalty": 1.5,
        "repeat_penalty": 1.0,
        "num_batch": 128,
    }
    configured_context = os.environ.get("R2_OLLAMA_NUM_CTX", "")
    context_tokens = _adaptive_context_tokens()
    if configured_context:
        try:
            requested_context = _runtime_decimal(configured_context)
        except ValueError:
            requested_context = 0
        # Mirror r2_ollama_context_tokens(): only accepted explicit overrides
        # replace the default adaptive tier.
        if 2048 <= requested_context <= 16384:
            context_tokens = requested_context
    options["num_ctx"] = context_tokens
    # Match the visible answer budget for a short foreground turn.
    options["num_predict"] = 512 if context_tokens < 4096 else 1024
    # Match r2.c exactly: unset and explicit zero both use Ollama's automatic
    # placement. Only a nonzero explicit layer count becomes a num_gpu option.
    if gpu_layers != 0:
        options["num_gpu"] = gpu_layers

    # Keep the expected answer in an earlier turn so the probe checks
    # conversational role and context handling on the real model.
    text_payload = {
        "model": MODEL,
        "messages": [
            {"role": "system", "content": "You are R2-3PO. Follow the user's request and preserve literal codes."},
            {"role": "user", "content": "The local readiness code is R2_READY."},
            {"role": "assistant", "content": "I have the readiness code."},
            {"role": "user", "content": "What code did I give you? Return exactly the code and nothing else."},
        ],
        "stream": False,
        "truncate": False,
        "shift": False,
        "think": False,
        "keep_alive": "10m",
        "options": options,
    }
    try:
        reply = _read_json(f"{api_base}/api/chat", timeout=timeout, payload=text_payload)
    except urllib.error.HTTPError as exc:
        _report_inference_http_error(exc, f"Ollama listed {MODEL} but real chat generation failed")
        return False
    except (OSError, ValueError, urllib.error.URLError, TimeoutError) as exc:
        print(f"ERROR: Ollama listed {MODEL} but real chat generation failed: {exc}", file=sys.stderr)
        return False

    message = reply.get("message")
    content = message.get("content") if isinstance(message, dict) else None
    if not isinstance(content, str) or not content.strip():
        thinking = message.get("thinking") if isinstance(message, dict) else None
        if isinstance(thinking, str) and thinking.strip():
            detail = "Ollama returned thinking output but no final answer text."
        else:
            detail = "Ollama returned an empty final answer field."
        print(f"ERROR: Ollama listed {MODEL} but chat generation produced no usable final answer. {detail}", file=sys.stderr)
        return False

    if content.strip() != "R2_READY":
        print(
            f"ERROR: Ollama listed {MODEL} but the foreground probe did not return its expected R2_READY marker.",
            file=sys.stderr,
        )
        return False

    if not _is_complete_assistant_turn(reply):
        print(
            f"ERROR: Ollama listed {MODEL} but text generation did not return a complete assistant turn "
            "(expected message.role=assistant and done=true without a generation limit).",
            file=sys.stderr,
        )
        return False

    # Check text-model placement before visual generation can evict it from memory.
    text_vram = None
    if require_gpu_offload:
        try:
            ps = _read_json(f"{api_base}/api/ps", timeout=min(8, max(1, timeout)))
            loaded = ps.get("models")
            if isinstance(loaded, list):
                active = next((item for item in loaded if _is_required_model(item, MODEL)), None)
                if active is not None:
                    text_vram = _reported_vram(active)
        except (OSError, ValueError, TypeError, urllib.error.URLError, TimeoutError):
            pass

    # Exercise the same 640x480 image dimensions, JSON response mode, GPU/context
    # policy and context-dependent output cap used by Visual.c. This catches
    # image-encoder/KV-cache OOMs that text-only readiness can miss.
    vision_context = int(options.get("num_ctx", 4096))
    vision_options = dict(options)
    # Visual.c does not override num_batch. Do not inherit the foreground
    # text request's smaller prompt-evaluation batch into this vision probe;
    # the readiness check must exercise the same inference options as runtime.
    vision_options.pop("num_batch", None)
    # Match Visual.c's non-thinking sampler rather than carrying the
    # foreground reasoning sampler into the image-bearing readiness probe.
    vision_options["temperature"] = 0.7
    vision_options["top_p"] = 0.8
    vision_options["num_predict"] = 512 if vision_context >= 8192 else 256
    try:
        vision_reply = _read_json(
            f"{api_base}/api/chat",
            timeout=timeout,
            payload={
                "model": VISION_MODEL,
                "format": "json",
                "messages": [
                    {
                        "role": "system",
                        "content": "Return only a JSON object with a string field named color. Identify the visible color of the large square.",
                    },
                    {
                        "role": "user",
                        "content": "What color is the large square? Return JSON with the key color.",
                        "images": [_vision_probe_image_base64()],
                    },
                ],
                "stream": False,
                "truncate": False,
                "shift": False,
                "think": False,
                "keep_alive": "10m",
                "options": vision_options,
            },
        )
    except urllib.error.HTTPError as exc:
        _report_inference_http_error(exc, f"{VISION_MODEL} image-bearing chat failed")
        return False
    except (OSError, ValueError, urllib.error.URLError, TimeoutError) as exc:
        print(f"ERROR: {VISION_MODEL} image-bearing chat failed: {exc}", file=sys.stderr)
        return False

    if not _is_complete_assistant_turn(vision_reply):
        print(
            f"ERROR: {VISION_MODEL} returned an incomplete or invalid assistant turn for the image-bearing probe "
            "(expected message.role=assistant and done=true without a generation limit).",
            file=sys.stderr,
        )
        return False

    vision_message = vision_reply.get("message")
    vision_content = vision_message.get("content") if isinstance(vision_message, dict) else None
    try:
        vision_data = json.loads(vision_content) if isinstance(vision_content, str) else {}
    except json.JSONDecodeError:
        vision_data = {}
    vision_color = vision_data.get("color") if isinstance(vision_data, dict) else None
    if not isinstance(vision_color, str) or vision_color.strip().casefold() != "blue":
        print(
            f"ERROR: {VISION_MODEL} failed the JSON known-color vision probe "
            "(expected the image-bearing reply to report color=blue).",
            file=sys.stderr,
        )
        return False

    vision_vram = None
    mixed_placement_verified = False
    if gpu_layers == 0:
        print("GPU policy: automatic placement (no explicit layer count sent).")
    else:
        print(f"GPU policy: requested {gpu_layers} model layers on the GPU.")

    # Keep the model warm during this check, then inspect Ollama's own process
    # report. A successful API request alone does not prove GPU offload.
    try:
        ps = _read_json(f"{api_base}/api/ps", timeout=min(8, max(1, timeout)))
        loaded = ps.get("models", [])
        active = next((item for item in loaded if _is_required_model(item, VISION_MODEL)), None) if isinstance(loaded, list) else None
        if active is None:
            print("GPU verification: visual model not present in /api/ps; placement remains unverified.")
        else:
            vision_vram = _reported_vram(active)
            if vision_vram is None:
                print("GPU verification: visual VRAM report is unavailable.")
            elif vision_vram > 0:
                vram = vision_vram
                print(f"GPU verification: Ollama reports {vram / (1024 ** 3):.2f} GiB allocated in GPU VRAM.")
                total_size = active.get("size", 0)
                try:
                    total_size = int(total_size)
                except (TypeError, ValueError):
                    total_size = 0
                if total_size > vram:
                    mixed_placement_verified = True
                    print(f"Mixed placement: model process reports {total_size / (1024 ** 3):.2f} GiB total with {vram / (1024 ** 3):.2f} GiB in VRAM; remaining model/runtime memory is outside GPU VRAM.")
            else:
                print("GPU verification: Ollama reports no VRAM allocation; inference may be CPU-only.")
    except (OSError, ValueError, urllib.error.URLError, TimeoutError) as exc:
        print(f"GPU verification unavailable: could not query Ollama /api/ps ({exc}).")

    # When the host explicitly requests GPU layers, a successful text reply is
    # not enough: require Ollama's process report to confirm that some model
    # memory really landed in VRAM. CPU-only success must not masquerade as a
    # successful GTX 1050 Ti policy preflight.
    if require_gpu_offload and (not text_vram or not vision_vram):
        print(
            "ERROR: GPU offload was required but Ollama did not report "
            "positive GPU VRAM allocation for both the text and visual models.",
            file=sys.stderr,
        )
        # An explicit zero for a loaded model is different from a missing
        # process report. Let the launcher try its smaller automatic settings
        # even when both generation requests completed without an HTTP error.
        if gpu_layers > 0 and None not in (text_vram, vision_vram) and 0 in (text_vram, vision_vram):
            models = ", ".join(model for model, vram in
                               ((MODEL, text_vram), (VISION_MODEL, vision_vram)) if vram == 0)
            detail = f"{models} reported zero VRAM at {gpu_layers} requested GPU layers."
            print(f"GPU placement: {detail}", file=sys.stderr)
            raise CapacityError(detail)
        return False

    print(f"Local Ollama is ready: {MODEL} passed text and {VISION_MODEL} passed image-bearing chat (replies omitted).")

    # Host-side diagnostic; lack of nvidia-smi access does not fail preflight.
    try:
        gpu = subprocess.run(
            ["nvidia-smi", "--query-gpu=name,memory.total,memory.used", "--format=csv,noheader"],
            capture_output=True, text=True, timeout=5, check=False,
        )
        if gpu.returncode == 0 and gpu.stdout.strip():
            print("NVIDIA hardware: " + "; ".join(gpu.stdout.strip().splitlines()))
        else:
            print("NVIDIA hardware: nvidia-smi did not report a usable device; check Ollama logs.")
    except (OSError, subprocess.TimeoutExpired):
        print("NVIDIA hardware: nvidia-smi unavailable; GPU backend detection is not confirmed.")
    return True


def preflight(wait_seconds: float = 0, timeout: float = 180, require_gpu_offload: bool = False) -> bool:
    try:
        return _preflight(wait_seconds, timeout, require_gpu_offload)
    except CapacityError:
        return False


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--wait-seconds", type=float, default=0,
                        help="wait this long for the local API/model to become available")
    parser.add_argument("--timeout", type=float, default=180,
                        help="timeout in seconds for each inference request")
    parser.add_argument("--require-gpu-offload", action="store_true",
                        help="fail unless Ollama reports VRAM allocation for both models")
    args = parser.parse_args()
    if args.timeout <= 0 or args.wait_seconds < 0:
        parser.error("--timeout must be positive and --wait-seconds cannot be negative")
    try:
        return 0 if _preflight(args.wait_seconds, args.timeout, args.require_gpu_offload) else 1
    except CapacityError:
        return CAPACITY_EXIT


if __name__ == "__main__":
    raise SystemExit(main())
