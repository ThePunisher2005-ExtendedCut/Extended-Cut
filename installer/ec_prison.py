"""Extended Cut release - prison level fixes, built from the player's own prison level files (nothing from the game ships).

1. Guard hair (retail packaging bug, Dec 1 2026): the prison officer IN_DOC_Officer1 (model light_officer2) wears the prop
   "DOC Hair" (props.tbl, prop_head) = p_hair_doc.rxm + p_hair_doc.ceg. Every build (PC, Xbox US / EU, PS2, Jan 2005
   beta) ships those two files ONLY in prison1.vpp - prison2 and prison3 have the same guard without his hair mesh, and
   a wrong piece floats at his head (Deck screenshot Nov 30, prison3). This copies the two files from prison1.vpp.
2. Noose mouth drip (prison3 only): env_kill_celld_head.rxe (the jail cell door's own 8.3 s drip, only in prison2.vpp)
   is copied into prison3.vpp; plugin v1.136+ fills the Prison Noose group's empty 2nd death effect with it
   (Extended Cut / Env-kill blood = Extended). Same as recipe tools\\5 Cut hunt\\recipes\\prison3_noose_drip.py.
Each file goes right after the last file of its own type, like the level's own layout.
"""
import zlib

import vpppatch as V  # noqa: E402,F401  (first: it adds the dev tools folder for vpp_pack)
import vpp_pack

HAIR = ('p_hair_doc.rxm', 'p_hair_doc.ceg')
DRIP = 'env_kill_celld_head.rxe'


def _names(a):
    return [f['raw'].split(b'\0')[0].decode('latin-1') for f in a['files']]


def _get(a, name):
    i = vpp_pack.index_of(a, name)
    if i < 0:
        return None
    f = a['files'][i]
    return zlib.decompress(f['stored']) if a['compressed'] else bytes(f['stored'][:f['size']])


def _has(a, name):
    return name.lower() in [n.lower() for n in _names(a)]


def wanted(which):
    """the files level prisonN should get"""
    return list(HAIR) + ([DRIP] if which == 3 else [])


def state(path, which):
    """'installed' / 'ready' / text of a problem"""
    try:
        a = vpp_pack.read(path)
    except Exception as ex:
        return 'prison%d.vpp could not be read (%s)' % (which, ex)
    if not any(n.lower() == 'light_officer2.rxc' for n in _names(a)):
        return 'prison%d.vpp is not the level we know (no prison officer model)' % which
    return 'installed' if all(_has(a, n) for n in wanted(which)) else 'ready'


def _put_after_type(a, name, body):
    ext = name.rsplit('.', 1)[1].lower()
    names = _names(a)
    same = [i for i, n in enumerate(names) if n.lower().endswith('.' + ext)]
    vpp_pack.put(a, name, body, at=(max(same) + 1) if same else len(names))


def build(path, which, prison1, prison2):
    """returns the new prisonN.vpp bytes (None = nothing to add). Raises ValueError with a readable reason."""
    a = vpp_pack.read(path)
    src1 = vpp_pack.read(prison1)
    src2 = vpp_pack.read(prison2) if which == 3 else None
    added = 0
    for n in wanted(which):
        if _has(a, n):
            continue
        body = _get(src2 if n == DRIP else src1, n)
        if body is None:
            raise ValueError('%s has no %s' % ('prison2.vpp' if n == DRIP else 'prison1.vpp', n))
        _put_after_type(a, n, body)
        added += 1
    return vpp_pack.build(a) if added else None
