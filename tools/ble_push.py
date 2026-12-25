# -*- coding: utf-8 -*-
"""
MoInk 纯蓝牙版（moink-ble 分支）独立推图脚本。

依赖：pip install bleak（Windows 10/11 / macOS / Linux 通用，需系统蓝牙已与
      设备配对过一次；配对码见设备屏幕或 /api/info 的 ble_pass）。

协议（与固件 src/ble_svc.c 顶部注释一致）：
  Service  6d6f696e-6b00-4000-8000-000000000001   ("moink")
  INFO     (Read)   6d6f696e-6b00-4000-8000-000000000002   设备信息 JSON
             （max_chunk = 分片上限；rx_active = 上一场断线残留）
  CTRL     (Write)  6d6f696e-6b00-4000-8000-000000000003
             [0x01][total u32 LE]  BEGIN（准备接收，total = 帧总字节 = 16 + 载荷）
             [0x02]                END（校验 CRC 后提交刷屏）
             [0x03]                ABORT（放弃本次）
             [0x0A]                EXIT_BLE（ble_on=0 重启回 WiFi 模式；需已配对加密）
  DATA     (Write)  6d6f696e-6b00-4000-8000-000000000004
             [seq u32 LE][payload ≤ max_chunk]  按序号分片发送
  STATUS   (Notify/Read) 6d6f696e-6b00-4000-8000-000000000005
             {"state":"idle|rx|refresh|err","got":n,"total":m,"err":e}

R1.4.4-ble2 第二批（2026-12-25 六方评审提速）：
  · 扫描：看到目标立刻返回（不再白等 6 秒）
  · 分片 = INFO 的 max_chunk（新固件 240；旧固件 200 自动兼容）
  · 突发流控：DATA 用 no-response 连发 32 包 → 等设备「rx」进度通知追平 → 下一批
  · 全程随时检查错误通知（秒级报错）；进度每 10% 打一行
  · err 15 = 屏正在刷屏 → 自动等几秒重试 BEGIN

用法：
  python tools/ble_push.py frame.bin                  # 推一帧（16B 头 + 2bpp 载荷）
  python tools/ble_push.py frame.bin --name-prefix MoInk-F698
  python tools/ble_push.py --info                     # 只连接并读设备信息（自检）
"""
import argparse
import asyncio
import json
import sys
import time

SVC = "6d6f696e-6b00-4000-8000-000000000001"
INFO = "6d6f696e-6b00-4000-8000-000000000002"
CTRL = "6d6f696e-6b00-4000-8000-000000000003"
DATA = "6d6f696e-6b00-4000-8000-000000000004"
STATUS = "6d6f696e-6b00-4000-8000-000000000005"
BURST = 32          # 每批连发包数（丢包多可调小到 16）
SCAN_TIMEOUT = 6.0


def _parse(s):
    try:
        j = json.loads(s)
        return j if isinstance(j, dict) else None
    except Exception:
        return None


async def _find(name_prefix):
    """快速扫描：看到以 name_prefix 开头的设备立刻返回（不用等满 6 秒）。"""
    from bleak import BleakScanner
    loop = asyncio.get_event_loop()
    fut = loop.create_future()

    def _cb(dev, adv):
        if fut.done():
            return
        name = getattr(dev, "name", None) or getattr(adv, "local_name", None)
        if name and name.startswith(name_prefix):
            fut.set_result(dev)

    scanner = BleakScanner(detection_callback=_cb)
    await scanner.start()
    try:
        return await asyncio.wait_for(fut, timeout=SCAN_TIMEOUT)
    except asyncio.TimeoutError:
        return None
    finally:
        try:
            await scanner.stop()
        except Exception:
            pass


async def _push_async(body, name_prefix, timeout_s, progress=None):
    from bleak import BleakClient
    total = len(body)
    tgt = await _find(name_prefix)
    if not tgt:
        return False, "没扫到蓝牙设备 %s*（设备没开机 / 不在蓝牙模式 / 距离太远）" % name_prefix
    notifies = []

    def _on_notify(_, d):
        j = _parse(bytes(d).decode(errors="replace"))
        if j is not None:
            notifies.append(j)

    async with BleakClient(tgt.address, timeout=20.0) as c:
        await c.start_notify(STATUS, _on_notify)
        info = None
        try:
            raw = await c.read_gatt_char(INFO)
            info = _parse(bytes(raw).decode(errors="replace"))
        except Exception:
            info = None
        new_fw = bool(info and "rx_active" in info)
        chunk = int((info or {}).get("max_chunk", 200) or 200)
        chunk = max(1, min(chunk, 240))
        burst = new_fw
        notifies.clear()
        t0 = time.time()

        async def send_begin(timeout):
            n0 = len(notifies)
            await c.write_gatt_char(CTRL, bytes([0x01]) + total.to_bytes(4, "little"), response=True)
            t = time.time()
            while time.time() - t < timeout:
                for j in notifies[n0:]:
                    if j.get("state") == "rx":
                        return 0, ""
                    if j.get("state") == "err":
                        return j.get("err", -1), "设备报错 err=%s" % j.get("err")
                await asyncio.sleep(0.05)
            return None, None

        # BEGIN：新固件会推 rx 通知；旧固件不推，等 0.5 秒没报错就开灌
        err, msg = await send_begin(4.0 if new_fw else 0.5)
        if err is None and not new_fw:
            err = 0
        retry = 0
        while err == 15 and retry < 3:          # 15 = 屏正在刷屏，等几秒重试
            retry += 1
            if progress:
                progress("屏正在刷屏，%d 秒后重试…" % (5 * retry))
            await asyncio.sleep(5 * retry)
            err, msg = await send_begin(4.0 if new_fw else 0.5)
            if err is None and not new_fw:
                err = 0
        if err:
            return False, "BEGIN 失败：%s" % (msg or ("err=%s" % err))
        # BEGIN 成功：清掉之前重试期间留下的旧 err/rx 通知，免得后面的错误检查误报旧账
        notifies.clear()

        seq = 0
        sent = 0
        next_pct = 10
        n_pkts = (total + chunk - 1) // chunk
        batch = BURST if burst else 1
        i = 0
        while i < n_pkts:
            n_send = min(batch, n_pkts - i)
            for _ in range(n_send):
                piece = body[i * chunk:(i + 1) * chunk]
                await c.write_gatt_char(DATA, seq.to_bytes(4, "little") + piece,
                                        response=not burst)
                seq += 1
                sent += len(piece)
                i += 1
                if progress and sent * 100 // total >= next_pct:
                    progress("已传 %d%%（%d / %d 字节）" % (sent * 100 // total, sent, total))
                    next_pct = (sent * 100 // total) // 10 * 10 + 10
            if burst and n_send == batch:
                # 等设备进度通知 got ≥ sent（或 err）
                t = time.time()
                ok = False
                while time.time() - t < 5.0:
                    bad = next((j for j in notifies if j.get("state") == "err"), None)
                    if bad:
                        return False, "传输中断：设备报错 %s" % bad
                    if any(j.get("state") == "rx" and j.get("got", 0) >= sent for j in notifies):
                        ok = True
                        break
                    await asyncio.sleep(0.02)
                if not ok:
                    # 通知可能丢了：读一次 STATUS 兜底
                    try:
                        j = _parse(bytes(await c.read_gatt_char(STATUS)).decode(errors="replace"))
                        if j and j.get("state") in ("rx", "refresh") and j.get("got", 0) >= sent:
                            ok = True
                        elif j and j.get("state") == "err":
                            return False, "传输中断：设备报错 %s" % j
                    except Exception:
                        pass
                if not ok:
                    return False, "等进度通知超时（已发 %d / %d 字节）" % (sent, total)
            elif not burst:
                bad = next((j for j in notifies if j.get("state") == "err"), None)
                if bad:
                    return False, "传输中断：设备报错 %s" % bad

        n0 = len(notifies)
        await c.write_gatt_char(CTRL, bytes([0x02]), response=True)
        t1 = time.time()
        while time.time() - t1 < timeout_s:
            for j in notifies[n0:]:
                if j.get("state") == "refresh":
                    return True, "已推完 %d B（%.1fs），设备开始刷屏" % (total, time.time() - t0)
                if j.get("state") == "err":
                    return False, "设备报错：%s" % j
            await asyncio.sleep(0.1)
        return False, "发了 END 但没等到 refresh 通知：%s" % notifies[-3:]


def push_ble(body, name_prefix="MoInk-", timeout_s=15.0, progress=None):
    """推一帧：body = 16B 帧头 + 2bpp 载荷（768x552 时载荷 105984 B，共 106000 B）。
    返回 (ok, msg)。progress(文字) 可选：接收进度回调。"""
    try:
        return asyncio.run(_push_async(body, name_prefix, timeout_s, progress))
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
    ap.add_argument("--name-prefix", default="MoInk-", help="广播名前缀（默认 MoInk-；两块屏同开时写完整名如 MoInk-F698）")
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
    ok, msg = push_ble(body, args.name_prefix, args.timeout,
                       progress=lambda m: (print(m, flush=True), None)[1])
    print(("OK " if ok else "失败 ") + msg)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
