"""Doc Post engine.

    python -m docpost run  <folder, AAF or video> [--status FILE] [--aaf FILE] [--video FILE] [--no-video] [--allow-missing]
                         [--fresh] [--no-clean] [--for eu|us|a name from places.txt] [--style documentary|reality|film]
    python -m docpost scan <folder, AAF or video> [--status FILE]

One run does everything: sorts, checks sync, cleans speech, mixes, exports the TV and YouTube versions with stems, checks the
exported files and writes the REAPER session they came from.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import pickle
import re
import sys
import threading
import traceback

from . import deliver, dialogue, intake, media, mix, places, report, styles, roles, rpp, sync
from .aaf_reader import AafError, read_aaf
from .model import Timeline

VERSION = 4             # raise when a stage's result changes, so that old results are not reused
VIDEO = (".mp4", ".mov", ".mxf", ".mkv", ".avi", ".m4v", ".mpg", ".mpeg", ".webm", ".mts", ".m2ts", ".wmv")
OUTPUT = "Doc Post"


class Cancelled(Exception):
    pass


class Status:
    """key=value lines the REAPER window reads while the engine works."""

    def __init__(self, path):
        self.path, self.values, self.lock = path, {}, threading.Lock()

    def set(self, **values):
        with self.lock:                     # several recordings are cleaned at the same time
            self._set(values)

    def _set(self, values):
        self.values.update({k: re.sub(r"[\r\n]+", " ", str(v)) for k, v in values.items()})
        if self.path:
            with open(self.path + ".part", "w", encoding="utf-8", newline="\n") as f:
                f.writelines(f"{k}={v}\n" for k, v in self.values.items())
            for attempt in range(20):       # the window may be reading the file at this moment
                try:
                    os.replace(self.path + ".part", self.path)
                    break
                except PermissionError:
                    __import__("time").sleep(0.02)

    def progress(self, low, high, stage):
        def step(fraction, message):
            if self.path and os.path.exists(self.path + ".cancel"):
                raise Cancelled()
            self.set(state="working", stage=stage, progress=f"{low + (high - low) * fraction:.3f}", message=message)
        return step


def open_input(path, aaf="", video=""):
    """A folder, an AAF or a video: whatever was dropped. Returns (folder, aaf, video)."""
    path = os.path.abspath(path)
    if os.path.isfile(path):
        if path.lower().endswith(".aaf"):
            aaf = aaf or path
        elif path.lower().endswith(VIDEO):
            video = video or path
        elif not path.lower().endswith(intake.SOUND):
            raise AafError("Choose the film's folder, its AAF or its video.")
        path = os.path.dirname(path)
    return path, aaf, video


def find_film(folder, aaf="", video=""):
    """(timeline, kind, file that names the film, videos, number of AAFs). kind: aaf, files or video."""
    try:
        aaf, videos, count = find_inputs(folder, aaf, video)
        return read_aaf(aaf), "aaf", aaf, videos, count
    except NoAaf as e:
        videos = e.videos
    only = videos[0] if len(videos) == 1 else None
    layers, others = intake.sound_files(folder, only)
    telling = [p for p in layers if roles.hint(os.path.splitext(os.path.basename(p))[0])]
    if layers and (telling or not videos):
        t = intake.from_files(layers, only, others)
        return t, "files", os.path.join(folder, os.path.basename(folder) or "Film"), videos, 0
    if len(videos) > 1:
        raise AafError(f"There are {len(videos)} videos here and no AAF. Choose the film itself instead of the folder.")
    if not videos:
        raise AafError("There is no AAF, video or sound file in this folder.")
    t = intake.from_video(only)
    if others or layers:
        t.add_issue("warning", "left-out", "Sound files next to the video were not used: their names do not say what they are.",
                    detail=", ".join(os.path.basename(p) for p in layers + others)[:200])
    return t, "video", only.path, videos, 0


class NoAaf(AafError):
    def __init__(self, videos):
        super().__init__("There is no AAF file in this folder.")
        self.videos = videos


def find_inputs(folder, aaf="", video=""):
    if not os.path.isdir(folder):
        raise AafError(f"The folder does not exist: {folder}")
    aafs, videos = [], []
    for root, dirs, files in os.walk(folder):
        dirs[:] = [d for d in dirs if d != OUTPUT]
        if root[len(folder):].count(os.sep) >= 2:
            dirs[:] = []
        for name in sorted(files):
            if name.startswith("._"):
                continue
            path = os.path.join(root, name)
            if name.lower().endswith(".aaf"):
                aafs.append(path)
            elif name.lower().endswith(VIDEO):
                videos.append(path)
    if not video:
        real = []
        for path in videos:
            try:
                info = sync.probe(path)
                if info.fps and info.width:
                    real.append(info)
            except media.MediaError:
                pass
        # Material the edit was made from can sit in the same folder; the reference is as long as the sequence.
        videos = real
    else:
        videos = [sync.probe(video)]
    if not aaf:
        if not aafs:
            raise NoAaf(videos)
        aaf = max(aafs, key=os.path.getmtime)
    return aaf, videos, len(aafs)


def pick_video(videos, timeline):
    if not videos:
        return None
    length = float(timeline.length)
    return min(videos, key=lambda v: (abs(v.duration - length) > max(180, length * 0.1), not v.has_audio,
                                      abs(v.duration - length)))


def check_video(timeline, video):
    if video is None:
        timeline.add_issue("warning", "no-video", "There is no reference video, so sync was not checked.")
        return
    difference = video.duration - float(timeline.length)
    if video.variable:
        timeline.add_issue("info", "video-variable", "The video's frame rate varies. It is treated as a steady one.", detail=f"{float(video.fps):.5g}")
    if abs(video.fps - timeline.fps) > 0.002:
        # The same film at another rate is fine: seconds stay seconds, and the sync check proves it. A film that was
        # sped up from 24 to 25 is not: every sound would have to be stretched.
        speed = float(timeline.fps / video.fps)
        if abs(speed - 1) > 0.02 and abs(difference) > 1 and abs(video.duration / float(timeline.length) / speed - 1) < 0.01:
            raise AafError(f"{os.path.basename(video.path)} plays faster or slower than the AAF: it was changed from {float(timeline.fps):.5g} to "
                           f"{float(video.fps):.5g} fps by changing its speed. Ask for a video at the speed of the edit.")
        timeline.add_issue("info", "rates-differ", "The AAF and the video have different frame rates. The sync check shows whether they match.",
                           detail=f"{float(timeline.fps):.5g}, {float(video.fps):.5g}")
    if abs(difference) > 1:
        timeline.add_issue("info", "video-length", f"The video is {difference:+.1f} s longer than the sequence.",
                           detail=f"{difference:+.1f}")


def check_handles(timeline):
    room = []
    for track, clip in timeline.clips():
        m = timeline.media.get(clip.sources[0].media) if clip.sources else None
        if m is not None and m.path and clip.role in ("VO", "DX", "AR", "?"):
            tail = m.duration - clip.offset - clip.length * clip.rate
            room.append(float(min(clip.offset, tail)))
    if len(room) >= 3 and sorted(room)[len(room) // 2] < 1:
        middle = max(0.0, sorted(room)[len(room) // 2])
        timeline.add_issue("warning", "short-handles", "Most speech clips have less than 1 s of spare sound at their ends. "
                           "Ask the editor for 10 s handles.", detail=f"{middle:.1f}")


def check_tracks(timeline):
    if timeline.drop and round(timeline.fps) > 30:
        timeline.add_issue("info", "ruler", "REAPER counts drop-frame differently at this frame rate, so its ruler reads "
                           "about two seconds off per hour. The sound is in the right place.")
    for t in timeline.tracks:
        if t.mute:
            timeline.add_issue("info", "muted-track", "The editor had this track muted. It stays muted.", track=t.name)
        if t.solo:
            timeline.add_issue("info", "solo", "The editor had this track on solo. Solo was not kept.", track=t.name)
    if "Pro Tools" in timeline.application or any("Pro Tools" in m.name for m in timeline.media.values()):
        n = sum(1 for _, c in timeline.clips() if re.match(r"(Fade |Sample accurate edit)", c.name))
        if n:
            timeline.add_issue("info", "rendered-fades", f"{n} rendered Pro Tools fades were kept as clips.", detail=n)


def describe(timeline, aaf, video):
    speech = {k: 0 for k in roles.ROLES}
    for t in timeline.tracks:
        speech[roles.hint(t.name) or "?"] += 1
    missing = 0
    finder = media.Finder(os.path.dirname(aaf), skip=os.path.join(os.path.dirname(aaf), OUTPUT))
    used = {s.media for _, c in timeline.clips() for s in c.sources}
    for m in timeline.media.values():
        if m.key in used and timeline.application != "video only" and not m.embedded and not finder.find(m)[0]:
            missing += 1
    return dict(aaf=aaf, sequence=timeline.name, application=timeline.application, fps=f"{float(timeline.fps):.3f}",
                start=timeline.timecode(0), length=report._length(timeline.length), tracks=len(timeline.tracks),
                clips=sum(1 for _ in timeline.clips()), files=len(used), missing=missing,
                video=video.path if video else "", names=", ".join(t.name for t in timeline.tracks)[:200])


def film_map(timeline, steps=400):
    """Where each kind of sound plays, for the picture in the window: "MX:0.100-0.250,..."."""
    lanes, length = {}, float(timeline.length) or 1.0
    for track, c in timeline.clips():
        if not c.mute and not track.mute:
            lane = next(name for name, roles_ in mix.BUSES.items() if c.role in roles_)
            used = lanes.setdefault(lane, [False] * steps)
            for i in range(max(0, int(float(c.start) / length * steps)), min(steps, int(float(c.end) / length * steps) + 1)):
                used[i] = True
    out = []
    for lane, used in lanes.items():
        begin = None
        for i, on in enumerate(used + [False]):
            if on and begin is None:
                begin = i
            elif not on and begin is not None:
                out.append(f"{lane}:{begin / steps:.4f}-{i / steps:.4f}")
                begin = None
    return ",".join(out)


def fingerprint(files, *choices):
    h = hashlib.sha1(f"{VERSION}{choices}".encode())
    for path in files:
        if path and os.path.isfile(path):
            s = os.stat(path)
            h.update(f"{path}|{s.st_size}|{s.st_mtime_ns}".encode())
    return h.hexdigest()


def run(folder, status, aaf="", video="", no_video=False, allow_missing=False, fresh=False, no_clean=False, where="", style=""):
    style = styles.STYLES[style or "documentary"]
    places.choose(where, 0)                 # a wrong name is told now, not after the cleaning
    status.set(state="working", stage="Looking at the film", progress="0", message="")
    timeline, kind, aaf, videos, _ = find_film(folder, aaf, video)
    reference = None if no_video and kind != "video" else videos[0] if kind != "aaf" and len(videos) == 1 else \
        pick_video(videos, timeline)
    check_video(timeline, reference)
    out = os.path.join(folder, OUTPUT, re.sub(r'[<>:"/\\|?*]', "_", os.path.splitext(os.path.basename(aaf))[0]).strip(". "))
    work = os.path.join(out, "Work")
    os.makedirs(work, exist_ok=True)
    mark = fingerprint([aaf, reference.path if reference else "", *(timeline.media if kind == "files" else ())],
                       kind, allow_missing, no_clean, style.code)
    save = os.path.join(work, "stages.pickle")
    done = {}
    if not fresh and os.path.isfile(save):
        try:
            with open(save, "rb") as f:      # written by this tool, on this computer
                old = pickle.load(f)
            if old.get("mark") == mark:
                done = old
        except Exception:
            done = {}
    if done and any(m.path and not os.path.isfile(m.path) for m in done["timeline"].media.values()):
        done = {}
    if done:
        timeline = done["timeline"]
    stages = done.get("stages", [])

    def finish(stage, **extra):
        stages.append(stage)
        done.update(mark=mark, timeline=timeline, stages=stages, **extra)
        with open(save + ".part", "wb") as f:
            pickle.dump(done, f)
        os.replace(save + ".part", save)

    if "media" not in stages:
        if kind == "video":
            status.progress(0.03, 0.12, "Taking the sound out of the video")(0, "")
            intake.extract(timeline, os.path.join(out, "Media"))
        else:
            media.prepare(timeline, aaf, os.path.join(out, "Media"), allow_missing, status.progress(0.03, 0.12, "Collecting the audio"))
        finish("media")
    if "label" not in stages:
        roles.label(timeline, status.progress(0.12, 0.2, "Sorting the clips"))
        if kind == "aaf":
            check_handles(timeline)
            check_tracks(timeline)
        else:
            intake.know_a_finished_mix(timeline)
        finish("label")
    status.set(map=film_map(timeline))
    if "sync" not in stages:
        result = sync.SyncResult()
        if reference is not None and reference.has_audio:
            result = sync.check(timeline, reference.path, status.progress(0.2, 0.25, "Checking sync"))
        if reference is not None and result.status == "none":
            timeline.add_issue("warning", "video-silent", "The video has no usable sound, so sync was not checked.")
        if result.offset:
            timeline.add_issue("info", "video-moved", f"The video was moved by {-result.offset * 1000:+.1f} ms to match.",
                               detail=f"{-result.offset * 1000:+.1f}")
        for track, clip, error in result.off:
            timeline.add_issue("error", "out-of-sync", f"\"{clip.name}\" is {error * 1000:+.1f} ms away from the video.",
                               clip.start, track.name, detail=f"{clip.name}, {error * 1000:+.1f}")
        if result.status == "failed" and reference is not None and abs(float(timeline.fps / reference.fps) - 1) > 0.02:
            timeline.add_issue("warning", "speed-changed", "The frame rates differ too: the video may have been sped up or slowed down. "
                               "Ask for a video at the speed of the edit.", detail=f"{float(timeline.fps):.5g}, {float(reference.fps):.5g}")
        if result.unsure:
            timeline.add_issue("info", "sync-unsure", f"{result.unsure} clips could not be compared with certainty.",
                               detail=result.unsure)
        finish("sync", sync=result)
    if "dialogue" not in stages:
        edited, speech = None, None
        if not no_clean:
            edited, speech = dialogue.work(timeline, _speech_folder(out), status.progress(0.25, 0.6, "Cleaning the speech"), style)
            for role, name, channel, found in speech.regions:
                if found.kept_original:
                    timeline.add_issue("warning", "not-cleaned", f"\"{name}\" could not be cleaned without touching words. "
                                       "It was left as it is.", detail=name)
            if speech.muted_doubles:
                timeline.add_issue("info", "double-mic", f"{speech.muted_doubles} clips repeat the same voice from a second "
                                   "microphone. They are muted.", detail=speech.muted_doubles)
            if speech.closed:
                timeline.add_issue("info", "open-mics", f"{speech.closed} microphones are turned down while only somebody else talks. "
                                   "The lines are on the clips.", detail=f"{speech.closed}, {speech.closed_seconds:.0f}")
            dialogue.soften_rest(edited)
        finish("dialogue", edited=edited, speech=speech)
    result, speech = done["sync"], done["speech"]
    base = os.path.splitext(os.path.basename(aaf))[0]
    made, lines = None, None
    if done["edited"] is not None:
        name = re.sub(r'[<>:"/\\|?*]', "_", base).strip(". ")[:60] or "Film"
        made = deliver.work(timeline, done["edited"], speech, reference, result, out, name,
                            status.progress(0.6, 0.98, "Mixing the film"), where)
        lines = mix.session_lines(made.mix) if made.mix and made.mix.tv else None
    status.progress(0.98, 1, "Writing the session")(0, "")
    project = _free_name(os.path.join(out, f"{base} - Doc Post.rpp"))
    rpp.write(timeline, project, reference.path if reference else "", result.offset, edited=done["edited"], lines=lines,
              length=(made.mix.first + made.mix.frames) / mix.SR if lines else 0.0)
    page = os.path.join(out, "Report.html")
    report.write(timeline, result, page, speech, made)
    counts = roles.summary(timeline)
    status.set(state="done", progress="1", message="", project=project, report=page, sync=result.status,
               checked=result.checked, worst=f"{max([w for _, w in result.regions.values()], default=0) * 1000:.1f}",
               review=sum(1 for i in timeline.issues if i.level != "info"),
               errors=sum(1 for i in timeline.issues if i.level == "error"),
               cleaned=speech.clips if speech else 0, filled=speech.filled if speech else 0,
               listen=os.path.join(out, "Listen") if (speech and speech.listen) or (made and made.listen) else "",
               **_made(made), length=report._length(timeline.length),
               **{f"role_{k if k != '?' else 'unsorted'}": counts[k] for k in roles.ROLES})
    return timeline, result, project


def _made(made):
    if not made or not made.files:
        return dict(final="")
    bad = [c.code for c in made.checks if c.status == "fail"]
    return dict(place=made.place.name, tvvideo=made.files.get("TVVIDEO", ""), final=made.folder, video=made.files.get("VIDEO", ""), tv=made.files["TV"], web=made.files["WEB"],
                tv_loudness=f"{made.own['TV']['loudness']:.1f}", web_loudness=f"{made.own['WEB']['loudness']:.1f}",
                stems=sum(k in made.files for k in deliver.STEMS), checks=made.status, failed=",".join(bad),
                passed=sum(c.status == "pass" for c in made.checks), warned=sum(c.status == "warn" for c in made.checks))


def _speech_folder(out):
    """A folder for the cleaned files that no earlier session plays from."""
    sessions = ""
    for name in os.listdir(out):
        if name.lower().endswith(".rpp"):
            with open(os.path.join(out, name), encoding="utf-8", errors="replace") as f:
                sessions += f.read().replace("/", "\\")
    n, name = 1, "Speech"
    while f"Media\\{name}\\" in sessions:
        n += 1
        name = f"Speech {n}"
    return os.path.join(out, "Media", name)


def _free_name(path):
    """Never overwrite a session somebody may have worked in."""
    stem, ext = os.path.splitext(path)
    n = 1
    while os.path.exists(path):
        n += 1
        path = f"{stem} {n}{ext}"
    return path


def main(argv=None):
    p = argparse.ArgumentParser(prog="docpost")
    p.add_argument("command", choices=("scan", "run"))
    p.add_argument("folder")
    p.add_argument("--status", default="")
    p.add_argument("--aaf", default="")
    p.add_argument("--video", default="")
    p.add_argument("--no-video", action="store_true")
    p.add_argument("--allow-missing", action="store_true")
    p.add_argument("--fresh", action="store_true")
    p.add_argument("--no-clean", action="store_true", help="only sort and check, leave the sound as it is")
    p.add_argument("--for", dest="where", default="", help="where the film goes: a short name from places.txt")
    p.add_argument("--style", default="", choices=["", *styles.STYLES], help="kind of film")
    a = p.parse_args(argv)
    status = Status(a.status)
    try:
        folder, a.aaf, a.video = open_input(a.folder, a.aaf, a.video)
        if a.command == "scan":
            status.set(state="working", stage="Looking at the folder", progress="0")
            timeline, kind, aaf, videos, count = find_film(folder, a.aaf, a.video)
            video = pick_video(videos, timeline)
            check_video(timeline, video)
            status.set(state="scanned", aafs=count, kind=kind, **describe(timeline, aaf, video))
        else:
            run(folder, status, a.aaf, a.video, a.no_video, a.allow_missing, a.fresh, a.no_clean, a.where, a.style)
    except Cancelled:
        status.set(state="cancelled", message="Stopped. Finished stages are kept.")
        return 3
    except media.MissingMedia as e:
        status.set(state="missing", message=f"{len(e.names)} audio files are missing", missing=len(e.names),
                   names="|".join(e.names[:40]))
        print("Missing:", *e.names, sep="\n  ", file=sys.stderr)
        return 2
    except (AafError, media.MediaError, places.PlaceError) as e:
        status.set(state="error", message=e)
        print(e, file=sys.stderr)
        return 1
    except Exception as e:
        traceback.print_exc()
        status.set(state="error", message=f"Unexpected problem: {type(e).__name__}: {e}")
        return 1
    for k, v in status.values.items():
        print(f"{k}={v}")
    return 0


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    sys.stderr.reconfigure(encoding="utf-8")
    sys.exit(main())
