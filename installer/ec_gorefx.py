r"""0.4.0 installer part "gorefx": gore effect files ADDED to the player's own mini.vpp (always loaded = every level),
all made from his own game files:
  - the gun interrogation blood pool: ec_bloodpool.rxe + ds_bloodpool.tga (ec_gunpool.py; from Mansion3.vpp / Meat1.vpp)
  - the bigger head gib piece: limb-neck.rxm x1.5 (the eye piece; same as tools\5 Cut hunt\gib_bigger.py, Deck-tested
    with plugin 1.63+). The extra head gib chunks use the game's own arm piece (no file needed).
"""
import math
import os
import struct
import sys
import tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import vpppatch as V  # noqa: E402,F401  (first: it adds the dev tools folder for vpp_pack)
import vpp_pack  # noqa: E402
import ec_gunpool  # noqa: E402
from ec_hooks import _get  # noqa: E402
from rxm_tool import Model  # noqa: E402

HEAD = 'limb-neck.rxm'
HEAD_SCALE = 1.5
BIG = 0.10          # retail radius ~0.077 m; scaled x1.5 ~0.115 m


def _radius(rxm):
    if rxm is None or len(rxm) < 0x1dc or struct.unpack_from('<I', rxm, 0x1c8)[0] not in (1, 2):
        return None
    return struct.unpack_from('<f', rxm, 0x1d8)[0]


def state(mini):
    try:
        a = vpp_pack.read(mini)
    except Exception as ex:
        return 'mini.vpp could not be read (%s)' % ex
    r = _radius(_get(a, HEAD))
    if r is None:
        return 'mini.vpp has no usable %s' % HEAD
    pool = ec_gunpool.state(mini)
    if pool == 'installed' and r > BIG:
        return 'installed'
    if pool not in ('installed', 'ready'):
        return pool
    return 'ready'


def _scaled_head(rxm, tmp):
    p = os.path.join(tmp, HEAD)
    open(p, 'wb').write(rxm)
    m = Model(p)
    c0 = struct.unpack_from('<3f', m.d, 0x1cc)
    r0 = struct.unpack_from('<f', m.d, 0x1d8)[0]
    fit0 = max(math.dist(c0, v[:3]) for v in m.vertices())
    margin = r0 / fit0 if fit0 > 0 else 1.0
    for i, v in enumerate(m.vertices()):
        m.set_vertex(i, [v[0] * HEAD_SCALE, v[1] * HEAD_SCALE, v[2] * HEAD_SCALE, *v[3:]])
    vs = m.vertices()
    lo = [min(v[k] for v in vs) for k in range(3)]
    hi = [max(v[k] for v in vs) for k in range(3)]
    c = [(lo[k] + hi[k]) / 2 for k in range(3)]
    r = max(math.dist(c, v[:3]) for v in vs) * margin
    struct.pack_into('<10f', m.d, 0x1cc, *c, r, *lo, *hi)
    o = p + '.out'
    m.save(o)
    return open(o, 'rb').read()


def build(mini, game):
    """returns the new mini.vpp bytes"""
    with tempfile.TemporaryDirectory() as tmp:
        mid = os.path.join(tmp, 'mini_pool.vpp')
        if ec_gunpool.state(mini) == 'installed':
            open(mid, 'wb').write(open(mini, 'rb').read())
        else:
            open(mid, 'wb').write(ec_gunpool.build(mini, game))
        a = vpp_pack.read(mid)
        head = _get(a, HEAD)
        if _radius(head) is not None and _radius(head) <= BIG:
            vpp_pack.put(a, HEAD, _scaled_head(head, tmp))
        return vpp_pack.build(a)


if __name__ == '__main__':
    if len(sys.argv) < 4:
        raise SystemExit('python ec_gorefx.py <mini.vpp in> <game folder> <mini.vpp out>')
    open(sys.argv[3], 'wb').write(build(sys.argv[1], sys.argv[2]))
    print('->', sys.argv[3], state(sys.argv[3]))
