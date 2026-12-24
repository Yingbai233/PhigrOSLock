# -*- coding: utf-8 -*-
"""把循环 BGM 打包成 assets/bgm_data.js（base64），供 file:// 下 WebAudio 解码/低频滤波使用。
音源是 128kbps VBR 的 Ogg Opus（立体声 48kHz），比原始 44.1kHz/16-bit PCM WAV 小约 90%。
"""
import base64, pathlib
ROOT = pathlib.Path(__file__).resolve().parent.parent
data = (ROOT / "assets" / "bgm_ambient_loop.ogg").read_bytes()
out = 'window.RPCN_BGM_BASE64 = "' + base64.b64encode(data).decode("ascii") + '";\n'
(ROOT / "assets" / "bgm_data.js").write_text(out, encoding="utf-8")
print("written", ROOT / "assets" / "bgm_data.js", len(out))