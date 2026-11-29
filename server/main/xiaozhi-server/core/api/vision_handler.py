import json
import copy
from aiohttp import web
from config.logger import setup_logging
from core.api.base_handler import BaseHandler
from core.utils.util import get_vision_url, is_valid_image_file
from core.utils.vllm import create_instance
from config.config_loader import get_private_config_from_api
from core.utils.auth import AuthToken
import base64
from typing import Tuple, Optional
from plugins_func.register import Action

TAG = __name__

# 设置最大文件大小为5MB
MAX_FILE_SIZE = 5 * 1024 * 1024


class VisionHandler(BaseHandler):
    def __init__(self, config: dict, peripheral_sessions=None):
        super().__init__(config)
        # 初始化认证工具
        self.auth = AuthToken(config["server"]["auth_key"])
        self.peripheral_sessions = peripheral_sessions

    def _find_peripheral_session(self, device_id: str, client_id: str):
        if not self.peripheral_sessions or not device_id:
            return None
        target_device = device_id.lower()
        candidates = []
        for session in list(self.peripheral_sessions):
            if getattr(session, "closed", False):
                continue
            conn = getattr(session, "conn", None)
            if conn is None or (getattr(conn, "device_id", "") or "").lower() != target_device:
                continue
            headers = getattr(conn, "headers", None) or {}
            conn_client_id = headers.get("client-id", "")
            if client_id and conn_client_id and conn_client_id != client_id:
                continue
            candidates.append(session)
        if not candidates:
            return None
        return max(
            candidates,
            key=lambda s: (
                getattr(s, "hardware_turn", None) is not None,
                getattr(s, "activity", 0),
                getattr(getattr(s, "conn", None), "session_id", ""),
            ),
        )

    async def _explain_with_botone(
        self, device_id: str, client_id: str, question: str, image_data: bytes, image_base64: str
    ) -> str:
        from core.providers.llm.botone.client import BotoneError
        from core.providers.llm.botone.session import ERROR_PROMPTS
        from core.providers.llm.botone.vision import detect_image_mime, explain_image

        session = self._find_peripheral_session(device_id, client_id)
        if session is None:
            raise ValueError("照片已收到，但设备连接已断开。")

        mime_type = detect_image_mime(image_data)
        had_cached = bool(
            isinstance(getattr(session, "vision_credentials", None), dict)
            and session.vision_credentials.get("baseUrl")
        )
        try:
            credentials = await session.get_vision_config()
            try:
                return await explain_image(credentials, question, image_base64, mime_type=mime_type)
            except BotoneError as err:
                if err.code == "authorization_required" and had_cached:
                    refreshed = await session.get_vision_config(refresh=True)
                    return await explain_image(refreshed, question, image_base64, mime_type=mime_type)
                raise
        except BotoneError as err:
            reasons = {
                "vision_output_limit": "识图模型用完了回答长度，还没有给出画面描述。",
                "vision_empty_answer": "识图模型没有返回画面描述。",
            }
            reason = reasons.get(err.code) or ERROR_PROMPTS.get(err.code, "视觉识别暂时不可用。")
            raise ValueError("照片已收到，但识图失败。" + reason) from err

    def _create_error_response(self, message: str) -> dict:
        """创建统一的错误响应格式"""
        return {"success": False, "message": message}

    def _verify_auth_token(self, request) -> Tuple[bool, Optional[str]]:
        """验证认证token"""
        # 测试模式：允许特定测试令牌或跳过验证
        auth_header = request.headers.get("Authorization", "")
        client_id = request.headers.get("Client-Id", "")

        # 允许测试客户端跳过认证（仅非 Botone 模式下）
        if client_id == "web_test_client" and not self.config.get("botone", {}).get("url"):
            device_id = request.headers.get("Device-Id", "test_device")
            return True, device_id

        if not auth_header.startswith("Bearer "):
            return False, None

        token = auth_header[7:]  # 移除"Bearer "前缀
        return self.auth.verify_token(token)

    async def handle_post(self, request):
        """处理 MCP Vision POST 请求"""
        response = None  # 初始化response变量
        try:
            # 验证token
            is_valid, token_device_id = self._verify_auth_token(request)
            if not is_valid:
                response = web.Response(
                    text=json.dumps(
                        self._create_error_response("无效的认证token或token已过期")
                    ),
                    content_type="application/json",
                    status=401,
                )
                return response

            # 获取请求头信息
            device_id = request.headers.get("Device-Id", "")
            client_id = request.headers.get("Client-Id", "")
            if device_id != token_device_id:
                raise ValueError("设备ID与token不匹配")
            # 解析multipart/form-data请求
            reader = await request.multipart()

            # 读取question字段
            question_field = await reader.next()
            if question_field is None:
                raise ValueError("缺少问题字段")
            question = await question_field.text()
            self.logger.bind(tag=TAG).debug(f"Question: {question}")

            # 读取图片文件
            image_field = await reader.next()
            if image_field is None:
                raise ValueError("缺少图片文件")

            # 读取图片数据
            image_data = await image_field.read()
            if not image_data:
                raise ValueError("图片数据为空")

            # 检查文件大小
            if len(image_data) > MAX_FILE_SIZE:
                raise ValueError(
                    f"图片大小超过限制，最大允许{MAX_FILE_SIZE/1024/1024}MB"
                )

            # 检查文件格式
            if not is_valid_image_file(image_data):
                raise ValueError(
                    "不支持的文件格式，请上传有效的图片文件（支持JPEG、PNG、GIF、BMP、TIFF、WEBP格式）"
                )

            # 将图片转换为base64编码
            image_base64 = base64.b64encode(image_data).decode("utf-8")

            if self.config.get("botone", {}).get("url"):
                result = await self._explain_with_botone(
                    device_id, client_id, question, image_data, image_base64
                )
            else:
                # 如果开启了智控台，则从智控台获取模型配置
                current_config = copy.deepcopy(self.config)
                read_config_from_api = current_config.get("read_config_from_api", False)
                if read_config_from_api:
                    current_config = await get_private_config_from_api(
                        current_config,
                        device_id,
                        client_id,
                    )

                if current_config.get("model_mode") == "omni":
                    from core.multimodal.vision import describe_image
                    result = await describe_image(current_config, image_data, question)
                else:
                    select_vllm_module = current_config["selected_module"].get("VLLM")
                    if not select_vllm_module:
                        raise ValueError("您还未设置默认的视觉分析模块")

                    vllm_type = (
                        select_vllm_module
                        if "type" not in current_config["VLLM"][select_vllm_module]
                        else current_config["VLLM"][select_vllm_module]["type"]
                    )

                    if not vllm_type:
                        raise ValueError(f"无法找到VLLM模块对应的供应器{vllm_type}")

                    vllm = create_instance(
                        vllm_type, current_config["VLLM"][select_vllm_module]
                    )

                    result = vllm.response(question, image_base64)

            return_json = {
                "success": True,
                "action": Action.RESPONSE.name,
                "response": result,
            }

            response = web.Response(
                text=json.dumps(return_json, separators=(",", ":")),
                content_type="application/json",
            )
        except ValueError as e:
            self.logger.bind(tag=TAG).error(f"MCP Vision POST请求异常: {e}")
            return_json = self._create_error_response(str(e))
            response = web.Response(
                text=json.dumps(return_json, separators=(",", ":")),
                content_type="application/json",
            )
        except Exception as e:
            self.logger.bind(tag=TAG).error(f"MCP Vision POST请求异常: {e}")
            return_json = self._create_error_response("处理请求时发生错误")
            response = web.Response(
                text=json.dumps(return_json, separators=(",", ":")),
                content_type="application/json",
            )
        finally:
            if response:
                self._add_cors_headers(response)
            return response

    async def handle_get(self, request):
        """处理 MCP Vision GET 请求"""
        try:
            vision_explain = get_vision_url(self.config)
            if vision_explain and len(vision_explain) > 0 and "null" != vision_explain:
                message = (
                    f"MCP Vision 接口运行正常，视觉解释接口地址是：{vision_explain}"
                )
            else:
                message = "MCP Vision 接口运行不正常，请打开data目录下的.config.yaml文件，找到【server.vision_explain】，设置好地址"

            response = web.Response(text=message, content_type="text/plain")
        except Exception as e:
            self.logger.bind(tag=TAG).error(f"MCP Vision GET请求异常: {e}")
            return_json = self._create_error_response("服务器内部错误")
            response = web.Response(
                text=json.dumps(return_json, separators=(",", ":")),
                content_type="application/json",
            )
        finally:
            self._add_cors_headers(response)
            return response
