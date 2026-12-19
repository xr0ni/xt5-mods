"""Stock addresses the emulator checks stub or plant, per firmware target. The literals in emu_mod_menu.py and
emu_ports.py are X-T5 4.31's; fw() returns where that code is on the target being built (XCAPE_TARGET, set by
tools/build.sh; default xt5-431, where fw() returns its argument). Only the functions that moved are listed.
4.32: every entry was matched by its code in the 4.32 image, not by offset arithmetic."""
import os

TARGET = os.environ.get('XCAPE_TARGET', 'xt5-431')
_MOVED = {
    'xt5-432': {
        0x1478DC8: 0x1478DD0,   # osd_install_plane
        0x147912C: 0x1479134,   # osd_convert_install call site
        0x149519C: 0x14951A4,   # cfg_read
        0x14C5DF4: 0x14C5DFC,   # AirDrop kernel task create
        0x14C6318: 0x14C6320,   # fuji_native_sleep (AirDrop worker + Linux wake)
        0x14C66A8: 0x14C66B0,   # kernel tick getter (AirDrop clock)
        0x14C6898: 0x14C68A0,   # task event post
        0x14C71DC: 0x14C71E4,   # (return address planted on a task stack)
        0x14C9780: 0x14C9788,   # D-cache clean (whole)
        0x14C97AC: 0x14C97B4,   # D-cache clean (loader's)
        0x14C9A18: 0x14C9A20,   # mapper
        0x15778A0: 0x15778A8,   # display-rect lookup
        0x2C78FD4: 0x2C79054,   # (return address planted on a task stack)
        0x2D14A38: 0x2D14AC8,   # still_jpeg_encode_start
        0x2D1BC80: 0x2D1BD10,   # still_exif_build helper
        0x2D1D914: 0x2D1D9A4,   # still_plane_resize
        0x2DF3750: 0x2DF3800,   # AirDrop Linux wake helper
        0x2E23CF8: 0x2E23DC8,   # AirDrop Linux SYSTEM shell request (rpmsg id 0x75)
        0x14C6B34: 0x14C6B3C,   # lock(id, timeout)
        0x14C6B94: 0x14C6B9C,   # unlock(id)
        0x2EBDAD0: 0x2EBDC68,   # row_to_readout
        0x2EC06DC: 0x2EC0874,   # readout_aspect
        0x2EC06E8: 0x2EC0880,   # 16:9 override cmp/tst
        0x2EC06EC: 0x2EC0884,   # 16:9 override b.hi/b.ne
    },
}
if TARGET != 'xt5-431' and TARGET not in _MOVED:
    raise SystemExit(f'emu_target: unknown XCAPE_TARGET {TARGET}')


def fw(address):
    """Where the 4.31 code at ADDRESS is on TARGET."""
    return _MOVED.get(TARGET, {}).get(address, address)
