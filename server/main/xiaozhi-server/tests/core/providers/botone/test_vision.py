import unittest
from types import SimpleNamespace
from unittest.mock import AsyncMock, patch

import httpx
from aiohttp import FormData, web
from aiohttp.test_utils import TestClient, TestServer

from core.api.vision_handler import VisionHandler
from core.providers.llm.botone.session import PeripheralSession
from core.utils.auth import AuthToken

# Minimal valid JPEG header + EOI so is_valid_image_file passes.
TINY_JPEG = b"\xff\xd8\xff\xe0\x00\x10JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00\xff\xd9"


class BotoneVisionHandlerTests(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.auth_key = "test-vision-auth-key"
        self.device_id = "1c:29:04:31:04:0c"
        self.client_id = "750f43f6-046f-4c80-aa70-7ee88c83554c"
        self.config = {
            "server": {"auth_key": self.auth_key, "vision_explain": "https://pod.example/mcp/vision/explain"},
            "botone": {"url": "https://botone.example", "secret": "s" * 32},
            "selected_module": {},
            "VLLM": {},
        }
        self.sessions = set()
        self.conn = SimpleNamespace(
            config=self.config,
            device_id=self.device_id,
            session_id="sess-1",
            headers={"client-id": self.client_id},
            server=SimpleNamespace(peripheral_sessions=self.sessions),
        )
        self.session = PeripheralSession(self.conn)
        self.session.owner = {
            "status": "bound",
            "bindingId": "dev-1:100",
            "issuer": "https://id.example",
            "subject": "user-1",
            "voiceSettings": {"chatModel": "deepseek-flash", "ttsModel": "speech-01-turbo", "ttsVoice": "v1"},
        }
        self.session._identity = AsyncMock(return_value={
            "issuer": "https://id.example",
            "subject": "user-1",
            "deviceId": self.device_id,
            "deviceKey": "k" * 64,
        })
        self.session.vision_credentials = {
            "baseUrl": "https://tokenone.example/v1",
            "apiKey": "sk-personal-key",
        }
        self.sessions.add(self.session)

        handler = VisionHandler(self.config, peripheral_sessions=self.sessions)
        app = web.Application()
        app.router.add_post("/mcp/vision/explain", handler.handle_post)
        self.client = TestClient(TestServer(app))
        await self.client.start_server()
        self.token = AuthToken(self.auth_key).generate_token(self.device_id)

    async def asyncTearDown(self):
        await self.client.close()

    async def _post_photo(self, question="这是什么", headers=None):
        form = FormData()
        form.add_field("question", question)
        form.add_field("file", TINY_JPEG, filename="camera.jpg", content_type="image/jpeg")
        req_headers = {
            "Device-Id": self.device_id,
            "Client-Id": self.client_id,
            "Authorization": f"Bearer {self.token}",
        }
        if headers:
            req_headers.update(headers)
        return await self.client.post("/mcp/vision/explain", data=form, headers=req_headers)

    async def test_uses_personal_tokenone_key_and_chat_model_fallback(self):
        sent = {}

        async def fake_post(url, headers=None, json=None):
            sent["url"] = url
            sent["headers"] = headers
            sent["json"] = json
            return httpx.Response(
                200,
                json={"choices": [{"message": {"content": "画面里是一杯拿铁咖啡。"}}]},
                request=httpx.Request("POST", url),
            )

        with patch("core.providers.llm.botone.vision.httpx.AsyncClient.post", side_effect=fake_post):
            resp = await self._post_photo("桌上是什么")
            self.assertEqual(resp.status, 200)
            body = await resp.json()
            self.assertEqual(body["success"], True)
            self.assertEqual(body["response"], "画面里是一杯拿铁咖啡。")

        self.assertEqual(sent["url"], "https://tokenone.example/v1/chat/completions")
        self.assertEqual(sent["headers"], {"Authorization": "Bearer sk-personal-key"})
        self.assertEqual(sent["json"]["model"], "deepseek-flash")
        self.assertNotIn("max_tokens", sent["json"])
        self.assertNotIn("max_completion_tokens", sent["json"])
        content = sent["json"]["messages"][0]["content"]
        self.assertEqual(content[0], {"type": "text", "text": "桌上是什么"})
        self.assertTrue(content[1]["image_url"]["url"].startswith("data:image/jpeg;base64,"))

    async def test_prefers_explicit_vision_model_over_chat_model(self):
        self.session.owner["voiceSettings"]["visionModel"] = "qwen-vl-max"
        captured_model = None

        async def fake_post(url, headers=None, json=None):
            nonlocal captured_model
            captured_model = json["model"]
            return httpx.Response(
                200,
                json={"choices": [{"message": {"content": [{"type": "text", "text": "一只猫"}]}}]},
                request=httpx.Request("POST", url),
            )

        with patch("core.providers.llm.botone.vision.httpx.AsyncClient.post", side_effect=fake_post):
            resp = await self._post_photo("看看")
            body = await resp.json()
            self.assertTrue(body["success"])
            self.assertEqual(body["response"], "一只猫")
            self.assertEqual(captured_model, "qwen-vl-max")

    async def test_refreshes_credentials_on_401_and_handles_quota_402(self):
        self.session.client = SimpleNamespace(
            request=AsyncMock(
                return_value={"tts": {"baseUrl": "https://tokenone.example/v1", "apiKey": "sk-fresh"}}
            )
        )
        calls = []

        async def fake_post(url, headers=None, json=None):
            calls.append(headers["Authorization"])
            if len(calls) == 1:
                return httpx.Response(401, json={"error": {"code": "invalid_api_key"}}, request=httpx.Request("POST", url))
            return httpx.Response(402, json={"error": {"code": "insufficient_quota"}}, request=httpx.Request("POST", url))

        with patch("core.providers.llm.botone.vision.httpx.AsyncClient.post", side_effect=fake_post):
            resp = await self._post_photo("看看")
            body = await resp.json()
            self.assertFalse(body["success"])
            self.assertEqual(body["message"], "照片已收到，但识图失败。模型账户的额度用完了。")
            self.assertEqual(calls, ["Bearer sk-personal-key", "Bearer sk-fresh"])

    async def test_reports_uploaded_photo_when_reasoning_exhausts_output_budget(self):
        async def fake_post(url, headers=None, json=None):
            return httpx.Response(200, json={"choices": [{
                "finish_reason": "length",
                "message": {"content": "", "reasoning_content": "internal reasoning"},
            }]})

        with patch("core.providers.llm.botone.vision.httpx.AsyncClient.post", side_effect=fake_post):
            body = await (await self._post_photo("看看")).json()
        self.assertFalse(body["success"])
        self.assertIn("照片已收到", body["message"])
        self.assertIn("回答长度", body["message"])

    async def test_blocks_web_test_client_auth_bypass_in_botone_mode(self):
        resp = await self._post_photo(
            "看看",
            headers={"Client-Id": "web_test_client", "Authorization": ""},
        )
        self.assertEqual(resp.status, 401)
