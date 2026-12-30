"""A copy of game/ made of hard links (no extra disk space), for the folders of the mods, boss rush, co-op, the
randomiser and the test level. Where links are not possible (game/ on another drive, a drive without them such as
exFAT, Python in Termux) the files are copied, once: a later build keeps the copies that still fit (NOTES 516, 517)."""
import os, shutil

PROBE = '.link_test'


def links_work(src, dst):
    """Can the file src have a hard link in the folder dst?"""
    p = os.path.join(dst, PROBE)
    try:
        if os.path.lexists(p):
            os.remove(p)
        os.link(src, p)
        os.remove(p)
        return True
    except (OSError, AttributeError):   # no os.link: Python in Termux
        return False


def is_copy(src, tp):
    """tp is the copy an earlier build made of src: the same size and time (FAT32 keeps every other second), and no
    hard link (then it would be a mod's file)."""
    a, b = os.stat(src), os.stat(tp)
    return b.st_nlink <= 1 and a.st_size == b.st_size and abs(a.st_mtime - b.st_mtime) <= 2


def link_tree(src, dst):
    links = None
    for d, ds, fs in os.walk(src):
        if d == src:   # a translation's backup of the original files is not part of the game
            ds[:] = [x for x in ds if not x.endswith('_backup') and x != '.disc_files']   # nor the update's
        t = os.path.join(dst, os.path.relpath(d, src))
        os.makedirs(t, exist_ok=True)
        for f in fs:
            sp, tp = os.path.join(d, f), os.path.join(t, f)
            if links is None:
                links = links_work(sp, dst)
            if os.path.exists(tp):
                if os.path.samefile(sp, tp) or (not links and is_copy(sp, tp)):
                    continue
                os.remove(tp)   # another file, or game/ has a new one here (an update, a translation)
            try:
                os.link(sp, tp)
            except (OSError, AttributeError):
                shutil.copy2(sp, tp)
