# -*- coding: utf-8 -*-
"""
MoInk 纯蓝牙版（moink-ble 分支）独立推图脚本。

依赖：pip install bleak（Windows 10/11 / macOS / Linux 通用，需系统蓝牙已与
      设备配对过一次；首次配对码见 /api/info 的 ble_pass，或 README 里的推导规则）。

协议（与固件 src/ble_svc.c 顶部注释一致）：
  Service  6d6f696e-6b00-4000-8000-000000000001   ("moink")
  INFO     (Read)   6d6f696e-6b00-4000-8000-000000000002   设备信息 JSON
  CTRL     (Write)  6d6f696e-6b00-4000-8000-000000000003
             [0x01][total u32 LE]  BEGIN（准备接收，total = 帧总字节 = 16 + 载荷）
             [0x02]                END（校验 CRC 后提交刷屏）
             [0x03]                ABORT（放弃本次）
             [0x0A]                EXIT_BLE（ble_on=0 重启回 WiFi 模式；需已配对加密）
  DATA     (Write)  6d6f696e-6b00-4000-8000-000000000004
             [seq u32 LE][payload ≤ 200B]  按序号分片发送
  STATUS   (Notify) 6d6f696e-6b00-4000-8000-000000000005
             {"state":"idle|rx|refresh|err","got":n,"total":m,"err":e}

用法：
  python tools/ble_push.py frame.bin                  # 推一帧（16B 头 + 2bpp 载荷）
  python tools/ble_push.py frame.bin --name-prefix MoInk-
  python tools/ble_push.py --info                     # 只连接并读设备信息（自检）
"""
import argparse
import asyncio
import sys
import time

SVC = "6d6f696e-6b00-4000-8000-000000000001"
INFO = "6d6f696e-6b00-4000-8000-000000000002"
CTRL = "6d6f696e-6b00-4000-8000-000000000003"
DATA = "6d6f696e-6b00-4000-8000-000000000004"
STATUS = "6d6f696e-6b00-4000-8000-000000000005"
CHUNK = 200


async def _find(name_prefix):
    from bleak import BleakScanner
    devs = await BleakScanner.discover(timeout=6.0)
    return next((d for d in devs if d.name and d.name.startswith(name_prefix)), None)


async def _push_async(body, name_prefix, timeout_s):
    from bleak import BleakClient
    tgt = await _find(name_prefix)
    if not tgt:
        return False, "没扫到蓝牙设备 %s*（设备没开机 / 不在蓝牙模式 / 距离太远）" % name_prefix
    total = len(body)
    notifies = []
    async with BleakClient(tgt.address, timeout=20.0) as c:
        await c.start_notify(STATUS, lambda _, d: notifies.append(bytes(d).decode(errors="replace")))
        notifies.clear()
        t0 = time.time()
        await c.write_gatt_char(CTRL, bytes([0x01]) + total.to_bytes(4, "little"), response=True)
        seq = 0
        for off in range(0, total, CHUNK):
            await c.write_gatt_char(DATA, seq.to_bytes(4, "little") + body[off:off + CHUNK], response=True)
            seq += 1
        notifies.clear()
        await c.write_gatt_char(CTRL, bytes([0x02]), response=True)
        t1 = time.time()
        while time.time() - t1 < timeout_s:
            for n in notifies:
                if '"state":"refresh"' in n:
                    return True, "已推完 %d B（%.1fs），设备开始刷屏" % (total, time.time() - t0)
                if '"state":"err"' in n:
                    return False, "设备报错：%s" % n
            await asyncio.sleep(0.2)
        return False, "发了 END 但没等到 refresh 通知：%s" % notifies[-3:]


def push_ble(body, name_prefix="MoInk-", timeout_s=15.0):
    """推一帧：body = 16B 帧头 + 2bpp 载荷（768x552 时载荷 105984 B，共 106000 B）。
    返回 (ok, msg)。"""
    try:
        return asyncio.run(_push_async(body, name_prefix, timeout_s))
    except Exception as e:
        return False, "BLE 异常：%r" % (e,)


async def _info_async(name_prefix):
    from bleak import BleakClient
    tgt = await _find(name_prefix)
    if not tgt:
        return False, "没扫到蓝牙设备 %s*" % name_prefix
    async with BleakClient(tgt.address, timeout=20.0) as c:
        v = await c.read_gatt_char(INFO)
        return True, "%s @ %s: %s" % (tgt.name, tgt.address, bytes(v).decode())


def main():
    ap = argparse.ArgumentParser(description="MoInk 纯蓝牙版推图工具")
    ap.add_argument("frame", nargs="?", help="帧文件：16B 帧头 + 2bpp 载荷（例 106000 B）")
    ap.add_argument("--name-prefix", default="MoInk-", help="广播名前缀（默认 MoInk-）")
    ap.add_argument("--info", action="store_true", help="只读设备信息（自检连接/配对）")
    ap.add_argument("--timeout", type=float, default=15.0, help="END 后等 refresh 通知秒数")
    args = ap.parse_args()

    if args.info:
        ok, msg = asyncio.run(_info_async(args.name_prefix))
        print(msg if ok else "失败：" + msg)
        return 0 if ok else 1

    if not args.frame:
        ap.error("需要 frame 文件，或 --info")
    body = open(args.frame, "rb").read()
    if len(body) < 17 or body[0] != 0xA5 or body[1] != 0x5A:
        print("这不像 MoInk 帧文件（应以 A5 5A 开头，16 字节头 + 2bpp 载荷）")
        return 2
    ok, msg = push_ble(body, args.name_prefix, args.timeout)
    print(("OK " if ok else "失败 ") + msg)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
