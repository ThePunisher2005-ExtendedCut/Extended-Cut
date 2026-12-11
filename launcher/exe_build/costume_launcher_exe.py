r"""Costume Launcher.exe - Windows start without installing Python (user, Nov 24 2026).

The .exe carries Python + tkinter + Pillow + numpy and runs launcher.py from ITS OWN folder (the launcher folder),
so the launcher code is not changed or frozen: launcher_settings.json, launcher.log and "Costume Library" stay in the
launcher folder exactly like with the .bat. Build: make_launcher_exe.py.
"""
import os
import sys
import runpy
import traceback

# everything the launcher's .py files import (PyInstaller only bundles what it sees here)
import tkinter, tkinter.ttk, tkinter.filedialog, tkinter.messagebox  # noqa: F401,E401
import numpy  # noqa: F401
from PIL import Image, ImageTk, ImageDraw, ImageFilter, ImageOps, ImageChops, ImageStat  # noqa: F401
import json, queue, threading, subprocess, shutil, time, re, io, base64, hashlib, struct, zlib, lzma, string  # noqa
import ctypes, ctypes.util, concurrent.futures, glob, math, random, tempfile, zipfile, datetime, collections  # noqa
import urllib.request, urllib.error, ssl, webbrowser, http.client  # noqa  (v1.5 launcher: update notice)


def show_error(msg):
    try:
        r = tkinter.Tk(); r.withdraw(); tkinter.messagebox.showerror("Costume Launcher", msg); r.destroy()
    except Exception:
        pass


def main():
    here = os.path.dirname(os.path.abspath(sys.executable))
    script = os.path.join(here, "launcher.py")
    if not os.path.isfile(script):
        show_error("launcher.py is not next to Costume Launcher.exe.\n\n"
                   "Keep the .exe in the launcher folder (the unpacked Costume Launcher zip) and start it from there.")
        return 1
    for name in ("stdout", "stderr"):            # windowed exe: no console - print() and tracebacks need a target
        if getattr(sys, name) is None:
            setattr(sys, name, open(os.devnull, "w"))
    os.chdir(here)
    sys.path.insert(0, here)
    sys.argv[0] = script
    try:
        runpy.run_path(script, run_name="__main__")
    except SystemExit as ex:
        return ex.code if isinstance(ex.code, int) else 0
    except Exception:
        tb = traceback.format_exc()
        try:
            with open(os.path.join(here, "launcher_crash.txt"), "w", encoding="utf-8") as f:
                f.write(tb)
        except OSError:
            pass
        show_error("The launcher stopped with an error.\n\nDetails: launcher_crash.txt and launcher.log in the "
                   "launcher folder.\n\n" + tb[-1500:])
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
