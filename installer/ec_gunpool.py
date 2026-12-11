r"""Gun interrogation blood pool (user, Nov 24: the 2004 Flashback video shows a big dark round pool under the thug's head
after the gun-to-head interrogation kill; no build has it). Puts into mini.vpp (always loaded = every level):
  ec_bloodpool.rxe  = the Mansion bear trap's effect with only its floor pool left (ds_bloodpool, grows over ~20 s;
                      same pool_only() as the meat hook / tiki kills)
  ds_bloodpool.tga  = the pool texture from Meat1.vpp, added to the mini.vpp bank that holds the other blood
                      particle textures (ds_bloodmist02)
The plugin (v1.63+) adds the effect "ec_bloodpool" to the game's effect list at run time and spawns it under the head.
Everything comes from the player's own Mansion3.vpp / Meat1.vpp.

  python ec_gunpool.py <mini.vpp in> <game folder> <mini.vpp out>
"""
import os
import sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import vpppatch as V  # noqa: E402
import vpp_pack  # noqa: E402
from ec_hooks import pool_only, _get, _banks, _lnames  # noqa: E402

POOL_RXE = 'ec_bloodpool.rxe'
POOL_TEX, NEAR_TEX = 'ds_bloodpool.tga', 'ds_bloodmist02.tga'


def state(mini):
    try:
        a = vpp_pack.read(mini)
    except Exception as ex:
        return 'mini.vpp could not be read (%s)' % ex
    tex = any(V.tname(e).lower() == POOL_TEX for n, b in _banks(a) for e in V.bank_entries(b))
    return 'installed' if POOL_RXE in _lnames(a) and tex else 'ready'


def build(mini, game):
    ship = os.path.join(game, 'dvd_pc', 'data', 'shipping')
    a = vpp_pack.read(mini)
    ma = vpp_pack.read(os.path.join(ship, 'Mansion', 'Mansion3.vpp'))
    me = vpp_pack.read(os.path.join(ship, 'Meat', 'Meat1.vpp'))
    bt = _get(ma, 'env_kill_bear_trp.rxe')
    if bt is None:
        raise ValueError('Mansion3.vpp has no env_kill_bear_trp.rxe')
    names = _lnames(a)
    if POOL_RXE not in names:
        last = max(i for i, n in enumerate(names) if n.endswith('.rxe'))
        vpp_pack.put(a, POOL_RXE, pool_only(bt), at=last + 1)
    src = next((e for n, b in _banks(me) for e in V.bank_entries(b) if V.tname(e).lower() == POOL_TEX), None)
    if src is None:
        raise ValueError('Meat1.vpp has no %s' % POOL_TEX)
    if not any(V.tname(e).lower() == POOL_TEX for n, b in _banks(a) for e in V.bank_entries(b)):
        tgt = next((n for n, b in _banks(a) if any(V.tname(e).lower() == NEAR_TEX for e in V.bank_entries(b))), None)
        if tgt is None:
            raise ValueError('mini.vpp: no texture bank with %s' % NEAR_TEX)
        b = V.get_entry(a, tgt); ents = V.bank_entries(b)
        ents.append({'off': None, 'w': src['w'], 'h': src['h'], 'fmt': src['fmt'], 'data': src['data'], 'name': src['name']})
        vpp_pack.put(a, tgt, V.bank_build(b, ents, 1))
        print('  %s added to %s' % (POOL_TEX, tgt))
    return vpp_pack.build(a)


if __name__ == '__main__':
    if len(sys.argv) < 4: raise SystemExit(__doc__)
    open(sys.argv[3], 'wb').write(build(sys.argv[1], sys.argv[2]))
    print('->', sys.argv[3], state(sys.argv[3]))
