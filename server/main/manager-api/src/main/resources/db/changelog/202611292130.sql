-- 注册 Podone esp32-s3-cam 视觉版固件类型到字典，供智控台 OTA 管理上传与下发（幂等）
INSERT INTO `sys_dict_data` (`id`, `dict_type_id`, `dict_label`, `dict_value`, `remark`, `sort`, `creator`, `create_date`, `updater`, `update_date`)
SELECT 101902, 101, 'Podone ESP32-S3-CAM 视觉版', 'esp32-s3-cam', 'Podone ESP32-S3-CAM 带摄像头固件', 2, 1, NOW(), 1, NOW()
FROM DUAL
WHERE NOT EXISTS (
    SELECT 1 FROM `sys_dict_data` WHERE `dict_type_id` = 101 AND `dict_value` = 'esp32-s3-cam'
);
