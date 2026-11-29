"""Analyze Pod camera frames with the owner's personal TokenONE vision model."""
import httpx

from .client import BotoneError, trusted_url

VISION_TIMEOUT_SECONDS = 30


def detect_image_mime(image_data: bytes) -> str:
    if image_data.startswith(b"\xff\xd8\xff"):
        return "image/jpeg"
    if image_data.startswith(b"\x89PNG\r\n\x1a\n"):
        return "image/png"
    if image_data.startswith((b"GIF87a", b"GIF89a")):
        return "image/gif"
    if image_data.startswith(b"RIFF") and len(image_data) >= 12 and image_data[8:12] == b"WEBP":
        return "image/webp"
    if image_data.startswith(b"BM"):
        return "image/bmp"
    if image_data.startswith((b"II*\x00", b"MM\x00*")):
        return "image/tiff"
    return "image/jpeg"


def _extract_content(payload) -> str:
    if not isinstance(payload, dict):
        return ""
    choices = payload.get("choices")
    if not isinstance(choices, list) or not choices:
        return ""
    message = choices[0].get("message") if isinstance(choices[0], dict) else None
    if not isinstance(message, dict):
        return ""
    content = message.get("content")
    if isinstance(content, str):
        return content.strip()
    if isinstance(content, list):
        parts = [
            item.get("text", "")
            for item in content
            if isinstance(item, dict) and isinstance(item.get("text"), str)
        ]
        return "".join(parts).strip()
    return ""


async def explain_image(
    credentials: dict,
    question: str,
    image_base64: str,
    mime_type: str = "image/jpeg",
) -> str:
    base_url = credentials.get("baseUrl", "")
    model = credentials.get("model", "")
    if not base_url or not model or not trusted_url(base_url):
        raise BotoneError("unavailable")

    headers = {"Authorization": "Bearer " + credentials["apiKey"]} if credentials.get("apiKey") else {}
    payload = {
        "model": model,
        "messages": [
            {
                "role": "user",
                "content": [
                    {"type": "text", "text": question or "请描述画面中的内容。"},
                    {
                        "type": "image_url",
                        "image_url": {"url": f"data:{mime_type};base64,{image_base64}"},
                    },
                ],
            }
        ],
    }

    try:
        async with httpx.AsyncClient(timeout=VISION_TIMEOUT_SECONDS, trust_env=False) as client:
            response = await client.post(
                base_url.rstrip("/") + "/chat/completions",
                headers=headers,
                json=payload,
            )
    except httpx.HTTPError as exc:
        raise BotoneError("unavailable") from exc

    if not response.is_success:
        body = {}
        try:
            error = response.json().get("error", {})
            if isinstance(error, dict):
                body = error
        except (ValueError, AttributeError):
            pass
        if response.status_code == 401:
            raise BotoneError("authorization_required")
        exhausted = response.status_code == 402 or body.get("code") in {
            "insufficient_quota",
            "token_quota_exceeded",
            "user_quota_exceeded",
        }
        raise BotoneError("quota_exhausted" if exhausted else "unavailable")

    try:
        data = response.json()
    except ValueError as exc:
        raise BotoneError("unavailable") from exc

    answer = _extract_content(data)
    if not answer:
        choices = data.get("choices") if isinstance(data, dict) else None
        choice = choices[0] if isinstance(choices, list) and choices else None
        if isinstance(choice, dict) and choice.get("finish_reason") == "length":
            raise BotoneError("vision_output_limit")
        raise BotoneError("vision_empty_answer")
    return answer
