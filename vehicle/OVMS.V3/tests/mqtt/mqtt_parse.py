#!/usr/bin/env python3
"""Parse captured MQTT wire bytes and report protocol level / topic aliases.

The capture proxy (mqtt_proxy.py) writes raw client->broker (`c2b`) and
broker->client (`b2c`) byte streams. Each stream is a concatenation of whole
MQTT control packets, so we reassemble the fixed header + remaining length
and decode the interesting packets (CONNECT, CONNACK, PUBLISH, SUBSCRIBE...).

The CONNACK properties are only decodable knowing the protocol level, which
comes from the CONNECT in the client->broker stream, so the level is carried
into the broker->client pass.

Usage: mqtt_parse.py [capture-dir]     (default: tests/work)
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

PACKET_NAMES = {
    1: 'CONNECT', 2: 'CONNACK', 3: 'PUBLISH', 4: 'PUBACK', 5: 'PUBREC',
    6: 'PUBREL', 7: 'PUBCOMP', 8: 'SUBSCRIBE', 9: 'SUBACK', 10: 'UNSUBSCRIBE',
    11: 'UNSUBACK', 12: 'PINGREQ', 13: 'PINGRESP', 14: 'DISCONNECT', 15: 'AUTH',
}

# MQTT 5 property identifiers and their wire types.
PROP_NAMES = {
    0x01: 'Payload Format Indicator',
    0x02: 'Message Expiry Interval',
    0x03: 'Content Type',
    0x08: 'Response Topic',
    0x09: 'Correlation Data',
    0x0B: 'Subscription Identifier',
    0x11: 'Session Expiry Interval',
    0x12: 'Assigned Client Identifier',
    0x13: 'Server Keep Alive',
    0x15: 'Authentication Method',
    0x16: 'Authentication Data',
    0x17: 'Request Problem Information',
    0x18: 'Will Delay Interval',
    0x19: 'Request Response Information',
    0x1A: 'Response Information',
    0x1C: 'Server Reference',
    0x1F: 'Reason String',
    0x21: 'Receive Maximum',
    0x22: 'Topic Alias Maximum',
    0x23: 'Topic Alias',
    0x24: 'Maximum QoS',
    0x25: 'Retain Available',
    0x26: 'User Property',
    0x28: 'Wildcard Subscription Available',
    0x29: 'Subscription Identifier Available',
    0x2A: 'Shared Subscription Available',
}

PROP_BYTE = {0x01, 0x17, 0x19, 0x24, 0x25, 0x28, 0x29, 0x2A}
PROP_U16 = {0x13, 0x21, 0x22, 0x23}
PROP_U32 = {0x02, 0x11, 0x18}
PROP_VARINT = {0x0B}
PROP_STR = {0x03, 0x08, 0x09, 0x12, 0x15, 0x16, 0x1A, 0x1C, 0x1F}
PROP_USER = {0x26}
PROP_KNOWN = (PROP_BYTE | PROP_U16 | PROP_U32 | PROP_VARINT | PROP_STR
              | PROP_USER)


def read_varint(buf, i):
    mult = 1
    val = 0
    while True:
        b = buf[i]
        i += 1
        val += (b & 0x7F) * mult
        if not (b & 0x80):
            return val, i
        mult *= 128
        if mult > 128 ** 4:
            raise ValueError('bad varint')


def read_u16(buf, i):
    return (buf[i] << 8) | buf[i + 1], i + 2


def read_u32(buf, i):
    return int.from_bytes(buf[i:i + 4], 'big'), i + 4


def read_str(buf, i):
    n, i = read_u16(buf, i)
    return bytes(buf[i:i + n]), i + n


def parse_props(buf, i):
    """Return (props_dict, new_index). Keys are human-readable property names."""
    plen, i = read_varint(buf, i)
    end = i + plen
    props = {}
    while i < end:
        pid = buf[i]
        i += 1
        name = PROP_NAMES.get(pid, f'0x{pid:02x}')
        if pid not in PROP_KNOWN:
            # Unknown property: we cannot know its width, so stop cleanly.
            props[name] = '<unknown, rest skipped>'
            i = end
            break
        if pid in PROP_BYTE:
            props[name] = buf[i]
            i += 1
        elif pid in PROP_U16:
            v, i = read_u16(buf, i)
            props[name] = v
        elif pid in PROP_U32:
            v, i = read_u32(buf, i)
            props[name] = v
        elif pid in PROP_VARINT:
            v, i = read_varint(buf, i)
            props[name] = v
        elif pid in PROP_STR:
            s, i = read_str(buf, i)
            props[name] = s
        elif pid in PROP_USER:
            k, i = read_str(buf, i)
            v, i = read_str(buf, i)
            props.setdefault(name, []).append((k, v))
    return props, end


def describe(data, label, level=None):
    print(f'=== {label}: {len(data)} bytes ===')
    i = 0
    alias_max = None
    alias_publishes = []
    seen_alias = False
    complete = 0
    while i < len(data):
        start = i
        if i + 1 >= len(data):
            print(f'  [trailing byte 0x{data[i]:02x}]')
            break
        b1 = data[i]
        i += 1
        ptype = b1 >> 4
        flags = b1 & 0x0F
        try:
            remlen, i2 = read_varint(data, i)
        except (IndexError, ValueError):
            print(f'  [cannot read remaining length at {i}]')
            break
        body = data[i2:i2 + remlen]
        truncated = len(body) < remlen
        i = i2 + remlen
        name = PACKET_NAMES.get(ptype, f'UNKNOWN({ptype})')
        extra = ''
        try:
            if ptype == 1:  # CONNECT
                j = 0
                pname, j = read_str(body, j)
                level = body[j]
                j += 1
                j += 1  # connect flags
                keepalive, j = read_u16(body, j)
                extra = f'proto={pname.decode()} level={level} keepalive={keepalive}'
                if level == 5:
                    props, j = parse_props(body, j)
                    extra += ' props={}' if not props else f' props={props}'
            elif ptype == 2:  # CONNACK
                ackflags = body[0]
                rc = body[1]
                extra = f'session_present={ackflags & 1} reason={rc}'
                if level == 5 and len(body) > 2:
                    props, _ = parse_props(body, 2)
                    if props:
                        extra += f' props={props}'
                        if 'Topic Alias Maximum' in props:
                            alias_max = props['Topic Alias Maximum']
                            extra += f' [TOPIC_ALIAS_MAX={alias_max}]'
            elif ptype == 3:  # PUBLISH
                qos = (flags >> 1) & 3
                j = 0
                topic, j = read_str(body, j)
                if qos > 0:
                    pid, j = read_u16(body, j)
                else:
                    pid = None
                props = {}
                if level == 5 and j <= len(body):
                    try:
                        props, j = parse_props(body, j)
                    except Exception as e:  # noqa: BLE001
                        props = {'<parse error>': str(e)}
                alias = props.get('Topic Alias')
                ta = f' TOPIC_ALIAS={alias}' if alias is not None else ''
                if alias is not None:
                    seen_alias = True
                    alias_publishes.append((topic, flags & 0x01, alias))
                pflags = ''
                if flags & 0x01:
                    pflags += ' retain'
                extra = (f'topic={topic.decode("utf-8", "replace")!r} '
                        f'qos={qos} pid={pid}{pflags}{ta}')
            elif ptype in (8, 10):  # SUBSCRIBE / UNSUBSCRIBE
                pid, j = read_u16(body, 0)
                extra = f'pid={pid}'
            elif ptype in (9, 11):  # SUBACK / UNSUBACK
                pid, j = read_u16(body, 0)
                extra = f'pid={pid}'
        except Exception as e:  # noqa: BLE001
            extra = f'[parse error: {e}] body={body.hex()}'
        if truncated:
            extra += f' (TRUNCATED, have {len(body)}/{remlen})'
        else:
            complete += 1
        print(f'  {name} flags=0x{flags:x} len={remlen} {extra}')
        if i <= start:
            break
    if label.startswith('C2B'):
        if seen_alias:
            print('  ** client used TOPIC ALIAS on outbound PUBLISH **')
            for topic, retain, alias in alias_publishes:
                print(f'     alias {alias}: topic={topic.decode("utf-8", "replace")!r}'
                      f'{" retain" if retain else ""}')
        else:
            print('  ** no outbound TOPIC ALIAS seen **')
    if label.startswith('B2C') and alias_max is not None:
        print(f'  ** broker advertised TOPIC_ALIAS_MAX={alias_max} **')
    print(f'  ({complete} complete packets)')
    return level, alias_max, alias_publishes


def load(path):
    try:
        with open(path, 'rb') as f:
            return f.read()
    except FileNotFoundError:
        return b''


def main():
    if len(sys.argv) > 1 and sys.argv[1] in ('-h', '--help', '-?'):
        print(__doc__.strip())
        return 0
    capdir = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, '..', 'work')
    c2b = load(os.path.join(capdir, 'mqtt_c2b.bin'))
    b2c = load(os.path.join(capdir, 'mqtt_b2c.bin'))
    if not c2b and not b2c:
        print('no capture data')
        return 1
    clevel, _, calias = describe(c2b, 'C2B (client->broker)')
    # The CONNACK properties are only decodable knowing the protocol level,
    # which comes from the CONNECT in the client->broker stream.
    blevel, balias_max, _ = describe(b2c, 'B2C (broker->client)', level=clevel)

    print('=== summary ===')
    print(f'  client protocol level: {clevel}')
    print(f'  broker protocol level: {blevel}')
    print(f'  broker topic alias maximum: {balias_max}')
    print(f'  outbound aliased PUBLISH packets: {len(calias)}')
    ok = clevel == 5 and bool(calias)
    print(f'  MQTT5 aliasing observed: {ok}')
    return 0 if ok else 2


if __name__ == '__main__':
    sys.exit(main())
