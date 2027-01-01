## 脱敏检查（必填）

- [ ] 已运行 `bash scripts/check-privacy.sh` 且结果为 0 命中（仅允许邮箱 `1017014456@qq.com`）
- [ ] 已确认本次改动未引入凭证 / token / 内网地址 / 本地绝对路径 / 设备唯一标识 / 云盘账号或直链 / 带时间戳的照片文件名

检查结果行（粘贴 `scripts/check-privacy.sh` 最后一行输出）：

```
PRIVACY_OK findings=0 allowed_contact_email=1017014456@qq.com (occurrences=N) ...
```

## 改动说明

- 改动内容：
- 验证方式（命令 / 期望输出）：
