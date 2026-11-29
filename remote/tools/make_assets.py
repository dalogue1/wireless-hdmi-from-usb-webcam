#!/usr/bin/env python3
"""
Build the test assets for the S31 test-pattern remote.

Renders each test with ffmpeg as baseline JPEG frames (4:2:0, standard
Huffman tables, no restart markers), which is what RTP/JPEG (RFC 2435)
requires, then packs everything into ../build/assets.bin, which is flashed into its
own 'assets' partition (no recompile needed to change the test media).

Usage:
    python3 make_assets.py                    # built-in tests
    python3 make_assets.py --clip my.mp4      # use your own video for the clip test

Needs ffmpeg with the drawtext filter (libfreetype).
"""
import argparse, glob, os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
OUT_BIN = os.path.join(HERE, "..", "build", "assets.bin")
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"

def caption(text, size):
    t = text.replace(":", r"\:")
    return (f"drawtext=fontfile={FONT}:text='{t}':x=24:y=24:fontsize={size}:"
            f"fontcolor=white:box=1:boxcolor=black@0.65:boxborderw=12")

def tests(clip, board="s31"):
    # name, width, height, fps, frames, ffmpeg lavfi source (or None for clip), quality
    if board == "sense":  # XIAO ESP32S3 Sense: 8 MB flash, MJPEG up to 720p
        T = [
            ("Color bars", 640, 480, 20, 1, "smptehdbars=s=640x480", 4),
            ("Color bars", 1280, 720, 20, 1, "smptehdbars=s=1280x720", 4),
            ("Frame counter", 1280, 720, 20, 40, "testsrc=s=1280x720:r=20", 6),
            ("Video clip", 1280, 720, 20, 60, None, 9),
        ]
        return [dict(name=n, w=w, h=h, fps=f, frames=fr, src=src, q=q, clip=clip,
                     label=f"TEST {i}/{len(T)}   {n}   {w}x{h}   {f} fps")
                for i, (n, w, h, f, fr, src, q) in enumerate(T, 1)]
    T = [
        ("Color bars", 640, 480, 30, 1, "smptehdbars=s=640x480", 4),
        ("Color bars", 1280, 720, 30, 1, "smptehdbars=s=1280x720", 4),
        ("Color bars", 1920, 1080, 30, 1, "smptehdbars=s=1920x1080", 4),
        ("Frame counter", 1280, 720, 30, 60, "testsrc=s=1280x720:r=30", 5),
        ("Motion stress", 1920, 1080, 30, 30, "testsrc2=s=1920x1080:r=30", 8),
        ("Video clip", 1280, 720, 30, 90, None, 6),
    ]
    out = []
    n = len(T)
    for i, (name, w, h, fps, frames, src, q) in enumerate(T, 1):
        label = f"TEST {i}/{n}   {name}   {w}x{h}   {fps} fps"
        out.append(dict(name=name, w=w, h=h, fps=fps, frames=frames, src=src,
                        q=q, label=label, clip=clip))
    return out

def render(t, tmp):
    fs = max(18, t["h"] // 24)
    vf = caption(t["label"], fs)
    if t["src"]:
        inp = ["-f", "lavfi", "-i", t["src"]]
    elif t["clip"]:
        inp = ["-i", t["clip"], "-an"]
        # Fit inside the frame; fill the unused sides with a blurred copy (handles
        # portrait phone video without black bars).
        W, H = t['w'], t['h']
        vf = (f"fps={t['fps']},split[a][b];"
              f"[a]scale={W}:{H}:force_original_aspect_ratio=increase,crop={W}:{H},boxblur=24:2,eq=brightness=-0.08[bg];"
              f"[b]scale={W}:{H}:force_original_aspect_ratio=decrease[fg];"
              f"[bg][fg]overlay=(W-w)/2:(H-h)/2," + vf)
    else:  # built-in clip: slow Mandelbrot zoom (lots of fine detail = realistic JPEG load)
        inp = ["-f", "lavfi", "-i",
               f"mandelbrot=s={t['w']}x{t['h']}:rate={t['fps']}:start_scale=2.5:end_scale=0.02:"
               f"end_pts=60:start_x=-0.743643887:start_y=0.131825904:maxiter=256"]
    d = tempfile.mkdtemp(dir=tmp)
    cmd = (["ffmpeg", "-v", "error", "-y"] + inp +
           ["-vf", vf + ",format=yuvj420p", "-frames:v", str(t["frames"]),
            "-c:v", "mjpeg", "-huffman", "default", "-q:v", str(t["q"]),
            os.path.join(d, "f%04d.jpg")])
    subprocess.run(cmd, check=True)
    files = sorted(glob.glob(os.path.join(d, "f*.jpg")))
    if len(files) != t["frames"]:
        sys.exit(f"{t['label']}: expected {t['frames']} frames, got {len(files)}")
    return [open(f, "rb").read() for f in files]

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--clip", help="your own video file for the 'Video clip' test")
    ap.add_argument("--board", choices=["s31", "sense"], default="s31",
                    help="s31: 16 MB flash, up to 1080p; sense: XIAO ESP32S3 Sense, 8 MB flash, up to 720p")
    a = ap.parse_args()
    global OUT_BIN
    limit = 0xDF0000
    if a.board == "sense":
        OUT_BIN = OUT_BIN.replace("assets.bin", "assets_sense.bin")
        limit = 0x4F0000
    if not shutil.which("ffmpeg"):
        sys.exit("ffmpeg not found")
    os.makedirs(os.path.dirname(OUT_BIN), exist_ok=True)
    tmp = tempfile.mkdtemp()
    blob = bytearray()
    frames_tab, tests_tab = [], []
    for t in tests(a.clip, a.board):
        fr = render(t, tmp)
        first = len(frames_tab)
        for j in fr:
            frames_tab.append((len(blob), len(j)))
            blob += j
        avg = sum(len(j) for j in fr) / len(fr)
        mbps = avg * 8 * t["fps"] / 1e6
        tests_tab.append((t, first, len(fr), avg, mbps))
        print(f"{t['label']:<55} frames={len(fr):3d}  avg={avg/1024:6.1f} KB  ~{mbps:5.1f} Mbps")
    shutil.rmtree(tmp)
    print(f"total asset size: {len(blob)/1048576:.2f} MB")

    # assets.bin layout (little-endian):
    #   "WXT1" u32 test_count u32 frame_count u32 data_offset
    #   tests  : test_count  x { char name[32]; u16 w,h; u16 fps; u16 rsvd; u32 first,count; u32 avg_kbps }
    #   frames : frame_count x { u32 off; u32 len }   (off is relative to data_offset)
    #   data   : concatenated baseline JPEG frames
    import struct
    hdr = struct.pack("<4sIII", b"WXT1", len(tests_tab), len(frames_tab), 0)
    tt = b"".join(struct.pack("<32sHHHHIII", t["name"].encode()[:31], t["w"], t["h"], t["fps"], 0,
                              first, cnt, int(mbps * 1000)) for t, first, cnt, avg, mbps in tests_tab)
    ft = b"".join(struct.pack("<II", off, ln) for off, ln in frames_tab)
    data_off = (len(hdr) + len(tt) + len(ft) + 4095) & ~4095
    hdr = struct.pack("<4sIII", b"WXT1", len(tests_tab), len(frames_tab), data_off)
    out = hdr + tt + ft
    out += b"\xff" * (data_off - len(out)) + bytes(blob)
    with open(OUT_BIN, "wb") as f:
        f.write(out)
    print("wrote", os.path.normpath(OUT_BIN), f"({len(out)/1048576:.2f} MB, partition is {limit/1048576:.1f} MB)")
    if len(out) > limit:
        sys.exit("assets.bin is larger than the assets partition")

if __name__ == "__main__":
    main()
