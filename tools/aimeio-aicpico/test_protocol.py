# -*- coding: utf-8 -*-
"""
aicpico.dll 的离线协议对拍

固件那一侧的解析/组帧逻辑是从 firmware/src/lib/aime.c 原样搬过来的
(aime_feed + handle_frame + send_response), 用来验证:

  1. DLL 发出的请求帧, 固件能不能正确解析 (长度/地址/序号/命令/校验和/转义)
  2. 固件回给 DLL 的响应帧, DLL 能不能正确解析并还原出卡号
"""
import subprocess
import sys
from pathlib import Path

EXE = str(Path(__file__).resolve().with_name("test_frames.exe"))

SYNC = 0xE0
ESC = 0xD0

CMD_CARD_DETECT = 0x42
CARD_MIFARE = 0x10
CARD_FELICA = 0x20


# ------------------------------------------------------------------ 固件侧
class FirmwareSide:
    """照抄 firmware/src/lib/aime.c 的 aime_feed"""

    def __init__(self):
        self.active = False
        self.buf = bytearray()
        self.escaping = False
        self.checksum = 0

    def feed(self, byte):
        """返回 True 表示凑齐并校验通过一帧"""
        if byte == SYNC:
            self.active = True
            self.buf = bytearray()
            self.escaping = False
            self.checksum = 0
            return False

        if not self.active:
            return False

        if byte == ESC:
            self.escaping = True
            return False

        if self.escaping:
            byte += 1
            self.escaping = False

        # 固件: len != 0 且 len == request.len 时, 下一个字节是校验和
        if len(self.buf) != 0 and len(self.buf) == self.buf[0]:
            ok = (self.checksum & 0xFF) == byte
            self.active = False
            return ok

        self.buf.append(byte)
        self.checksum += byte
        return False


def fw_build_response(req, status, payload):
    """照抄固件 send_response: len,addr,seq,cmd,status,plen,payload,checksum + 转义"""
    resp = bytearray()
    resp.append(6 + len(payload))
    resp.append(req[1])          # addr
    resp.append(req[2])          # seq
    resp.append(req[3])          # cmd
    resp.append(status)
    resp.append(len(payload))
    resp += payload
    resp.append(sum(resp) & 0xFF)

    out = bytearray([SYNC])
    for c in resp:
        if c in (SYNC, ESC):
            out.append(ESC)
            c -= 1
        out.append(c)
    return bytes(out)


def card_detect_payload_mifare(uid4):
    return bytes([1, CARD_MIFARE, len(uid4)]) + bytes(uid4)


def card_detect_payload_felica(idm):
    return bytes([1, CARD_FELICA, 16]) + bytes(idm) + bytes(8)   # idm + pmm(8)


# ------------------------------------------------------------------ 跑 DLL
def run(*args):
    r = subprocess.run([EXE] + list(args), capture_output=True, text=True)
    return r.returncode, r.stdout.strip(), r.stderr.strip()


def check_dll_request(name, expect_cmd, expect_payload=None):
    rc, out, err = run('gen', name)
    if rc != 0:
        return False, 'DLL 生成 %s 失败: %s' % (name, err)

    wire = bytes.fromhex(out)
    fw = FirmwareSide()
    got = None
    for b in wire:
        if fw.feed(b):
            got = bytes(fw.buf)
            break

    if got is None:
        return False, '%s: 固件侧没能解析出帧 (bytes=%s)' % (name, out)

    # 固件自定义帧结构: len,addr,seq,cmd,plen,payload,checksum
    if got[0] != len(got):
        return False, '%s: 长度字节 %d != 实际 %d' % (name, got[0], len(got))
    if got[3] != expect_cmd:
        return False, '%s: 命令字节 %02x != 期望 %02x' % (name, got[3], expect_cmd)
    if expect_payload is not None and bytes(got[5:5 + got[4]]) != expect_payload:
        return False, '%s: payload 不符' % name

    return True, '%s: 固件解析 OK (cmd=%02x seq=%02x plen=%d)' % (name, got[3], got[2], got[4])


def check_dll_response(payload, kind, expect_text):
    """用固件格式组一个响应, 让 DLL 解析"""
    req = bytes([6, 0x00, 0x5A, CMD_CARD_DETECT, 0x00])   # 构造一个请求头给响应复用
    resp = fw_build_response(req, 0x00, payload)
    rc, out, err = run('parse', resp.hex())
    if rc != 0:
        return False, '%s: DLL 没能解析响应 (%s)' % (kind, out or err)
    if expect_text not in out:
        return False, '%s: DLL 解析结果不符合预期\n    got: %s\n    want contains: %s' % (kind, out, expect_text)
    return True, '%s: DLL 解析 OK -> %s' % (kind, out)


def bcd_aime_id(uid):
    """独立实现一遍 DLL 的映射规则: UID -> 20 位十进制 -> 10 字节 BCD"""
    v = int.from_bytes(bytes(uid), 'big')
    dec = '%020d' % v
    out = bytearray()
    for i in range(10):
        out.append((int(dec[2 * i]) << 4) | int(dec[2 * i + 1]))
    return bytes(out)


def check_bcd(data):
    """segatools (iccard/aime.c) 的硬性要求: 每个 nibble 必须 <= 9"""
    for b in data:
        if (b >> 4) > 9 or (b & 0x0F) > 9:
            return False
    return True


def main():
    checks = []

    # 1. DLL 发出的各类请求, 固件侧能否解析
    checks.append(check_dll_request('start', 0x40, bytes([0x03])))
    checks.append(check_dll_request('detect', 0x42, b''))
    checks.append(check_dll_request('stop', 0x41, b''))
    checks.append(check_dll_request('version', 0x30, b''))
    checks.append(check_dll_request('led', 0x81, bytes([0x11, 0x22, 0x33])))

    # 2. 固件的响应, DLL 能否解析出卡号
    uid4 = bytes([0x11, 0x22, 0x33, 0x44])
    checks.append(check_dll_response(card_detect_payload_mifare(uid4),
                                     'MIFARE 4字节 UID',
                                     'aime_id=' + bcd_aime_id(uid4).hex()))

    uid7 = bytes([0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07])
    checks.append(check_dll_response(card_detect_payload_mifare(uid7),
                                     'MIFARE 7字节 UID',
                                     'aime_id=' + bcd_aime_id(uid7).hex()))

    # 极限值: 8 字节 UID 全 FF (十进制 20 位整)
    uid8 = bytes([0xFF] * 8)
    checks.append(check_dll_response(card_detect_payload_mifare(uid8),
                                     'MIFARE 8字节 UID 边界',
                                     'aime_id=' + bcd_aime_id(uid8).hex()))

    idm = bytes([0x01, 0xA2, 0xB3, 0xC4, 0xD5, 0xE6, 0xF7, 0x08])
    checks.append(check_dll_response(card_detect_payload_felica(idm),
                                     'FeliCa', 'idm=' + idm.hex()))

    checks.append(check_dll_response(bytes([0]), '无卡', 'card=none'))

    # 3. segatools 的硬性要求: classic Aime 的 10 字节必须是合法 BCD
    for uid in (uid4, uid7, uid8):
        bcd = bcd_aime_id(uid)
        checks.append((check_bcd(bcd),
                       'BCD 合法性检查 UID=%s -> %s' % (uid.hex(), bcd.hex())
                       + ('' if check_bcd(bcd) else '  <= nibble 超过 9, segatools 会拒绝!')))

    ok = True
    for good, msg in checks:
        print(('  [OK]   ' if good else '  [FAIL] ') + msg)
        ok = ok and good

    print()
    print('结论: ' + ('DLL 与固件的帧协议、卡号格式都对得上' if ok else '存在不一致, 见上面 FAIL'))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
