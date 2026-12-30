"""The one-page report, in Bulgarian."""
from __future__ import annotations

import html

from .roles import ROLES, summary

ROLE_BG = {"VO": "диктор", "DX": "интервю и реч", "AR": "архив", "MX": "музика", "FX": "ефекти", "?": "неподредени"}
REASONS = {"speech, but nothing says if it is narration": "има реч, но не личи дали е диктор или интервю",
           "sounds like music": "звучи като музика", "neither speech nor music": "нито реч, нито музика",
           "speech on an effects track": "реч на писта за ефекти", "speech on a music track": "реч на писта за музика",
           "no speech on a narration track": "няма реч на писта за диктор", "silent": "тишина"}
TEXT = {"several-sequences": "В AAF има няколко секвенции. Използвана е", "no-timecode": "В AAF няма начален таймкод",
        "picture-rate": "Картината и таймкодът са с различна честота на кадрите",
        "unknown-segment": "Част от монтажа не е преобразувана", "effect": "Ефект не е пренесен, клипът свири без него",
        "clip-pan": "Панорама на клип не е пренесена", "combiner": "Каналите на клип са монтирани различно, взет е първият",
        "variable-speed": "Променлива скорост не е пренесена, клипът е с нормална", "reverse": "Клип наобратно не е обърнат",
        "speed": "Клип с променена скорост", "broken-reference": "Клип сочи към звук, който го няма в AAF",
        "no-file": "Клип не води до звуков файл", "missing-media": "Липсващ файл, тук е тишина",
        "ambiguous-media": "Няколко различни файла с едно име, използван е", "beyond-end": "Клип продължава след края на файла",
        "short-handles": "Малко запас в краищата на клиповете (в секунди)", "solo": "Писта със Solo при монтажиста",
        "muted-track": "Заглушена писта при монтажиста", "video-length": "Видеото и секвенцията са с различна дължина (в секунди)",
        "video-rate": "Видеото е с друга честота на кадрите", "video-moved": "Видеото е преместено, за да съвпадне (в милисекунди)",
        "no-video": "Няма видео, синхронът не е проверен", "video-silent": "Видеото е без звук, синхронът не е проверен",
        "out-of-sync": "Клип не съвпада със звука във видеото (в милисекунди)", "sync-unsure": "Клипове без сигурна проверка на синхрона",
        "stereo-joined": "Лявото и дясното на стерео клипове бяха на две писти, събрани са",
        "ruler": "При този таймкод линийката на REAPER се разминава с около 2 секунди на час. Звукът е на място",
        "nested": "Вложена секвенция е разгъната на клиповете си, провери я",
        "not-cleaned": "Запис не можа да се изчисти, без да пострадат думи, и е оставен какъвто е",
        "double-mic": "Клипове със същия глас от втори микрофон, заглушени са",
        "rendered-fades": "Pro Tools е записал фейдовете като отделни клипове"}


STYLE = """body{font:16px/1.5 "Segoe UI",sans-serif;max-width:900px;margin:32px auto;padding:0 20px;color:#222}
h1{font-size:26px}h2{font-size:19px;margin-top:28px}table{border-collapse:collapse;width:100%}
td,th{border-bottom:1px solid #ddd;padding:6px 10px 6px 0;text-align:left;vertical-align:top}
.error{color:#b3261e;font-weight:600}.note{color:#666}"""


def write(timeline, sync, path, speech=None):
    e = html.escape
    drop = " drop-frame" if timeline.drop else ""
    files = len({s.media for _, c in timeline.clips() for s in c.sources})
    counts = summary(timeline)
    facts = [f"Програма: {timeline.application or 'неизвестна'}",
             f"Начало {timeline.timecode(0)}, дължина {_length(timeline.length)}, {_rate(timeline.fps)} кадъра{drop}",
             f"Писти: {len(timeline.tracks)}, клипове: {sum(counts.values())}, файлове: {files}",
             "Подредени като: " + ", ".join(f"{ROLE_BG[r]} {counts[r]}" for r in ROLES if counts[r])]
    out = [f"<!doctype html><html lang=bg><meta charset=utf-8><title>Doc Post: {e(timeline.name)}</title>",
           f"<style>{STYLE}</style><h1>Doc Post: {e(timeline.name)}</h1>", _list(facts), "<h2>Синхрон</h2>"]
    head, details = _sync(sync)
    out += [f"<p{' class=error' if sync.status == 'failed' else ''}>{e(head)}</p>", _list(details)]
    if speech and speech.clips:
        out += ["<h2>Говор</h2>", _list(_speech(speech)), _recordings(speech)]
    order = {"error": 0, "warning": 1, "info": 2}
    issues = sorted(timeline.issues, key=lambda i: (order[i.level], i.time if i.time is not None else -1))
    todo, notes = [i for i in issues if i.level != "info"], [i for i in issues if i.level == "info"]
    out.append("<h2>За преглед</h2>")
    if todo:
        out.append("<table><tr><th>Таймкод<th>Писта<th>Какво</tr>")
        out += [f"<tr{' class=error' if i.level == 'error' else ''}><td>{_tc(timeline, i)}<td>{e(i.track)}<td>{e(text(i))}</tr>"
                for i in todo]
        out.append("</table>")
    else:
        out.append("<p>Няма нищо.</p>")
    if notes:
        out += ["<h2>За сведение</h2>",
                _list([f"{' '.join(x for x in (_tc(timeline, i), i.track, text(i)) if x)}" for i in notes])]
    done = "Говорът е почистен и изравнен. Музиката и ефектите са както ги е пратил монтажистът. " if speech and speech.clips else \
        "Звукът не е чистен и изравняван. "
    out.append(f"<p class=note>{done}Миксът още не е правен. Оригиналната подредба е в сесията, заглушена.</p></html>")
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(x for x in out if x))


def _speech(s):
    lines = [f"Обработени клипове: {s.clips}"]
    for role in ROLES:
        a, b = s.before.get(role), s.after.get(role)
        if a:
            lines.append(f"Сила на „{ROLE_BG[role]}“: преди от {min(a):.0f} до {max(a):.0f} LUFS, сега от {min(b):.0f} до {max(b):.0f}")
    if s.filled:
        lines.append(f"Паузи, запълнени със звук от стаята: {s.filled}")
    if s.unfilled:
        lines.append(f"Паузи, за които няма чист звук от стаята: {s.unfilled}")
    if s.listen:
        lines.append("За сравнение: папка Listen, файлове „Speech 1 before“ и „Speech 2 after“, еднакво силни")
    return lines


def _recordings(s):
    rows = []
    for role, name, channel, f in s.regions:
        fixed = [x for x in (f"брум {f.hum:.0f} Hz" if f.hum else "", f"щраквания: {f.clicks}" if f.clicks else "",
                             "оставен какъвто е" if f.kept_original else "") if x]
        noise = f"{f.noise_before:.0f} → {f.noise_after:.0f} dB" if f.noise_before > -100 else "няма паузи"
        rows.append(f"<tr><td>{html.escape(name)}{f', канал {channel}' if channel else ''}<td>{ROLE_BG[role]}<td>{noise}"
                    f"<td>{', '.join(fixed) or 'няма'}</tr>")
    rows = list(dict.fromkeys(rows))
    more = f"<p class=note>И още {len(rows) - 40}.</p>" if len(rows) > 40 else ""
    return "<table><tr><th>Запис<th>Какво е<th>Шум в паузите<th>Поправено</tr>" + "".join(rows[:40]) + "</table>" + more


def _list(items):
    return "<ul>" + "".join(f"<li>{html.escape(x)}</li>" for x in items) + "</ul>" if items else ""


def text(issue):
    if issue.code == "label":
        count, role, reason = issue.detail.split("|", 2)
        reason = REASONS.get(reason, reason.replace("track says", "пистата казва").replace("file name says", "файлът казва"))
        return f"{count} клип(а) са сложени като „{ROLE_BG[role]}“: {reason}"
    base = TEXT.get(issue.code, issue.message)
    return f"{base}: {issue.detail}" if issue.detail else base


def _sync(r):
    if not r.checked:
        return "Не е доказан. Няма видео със звук, който да съвпада с някой клип.", []
    head = {"ok": "Минава.", "shifted": "Минава, след като видеото беше преместено.", "failed": "Не минава."}[r.status]
    lines = []
    for key, name in (("start", "начало"), ("middle", "среда"), ("end", "край")):
        count, worst = r.regions.get(key, (0, 0.0))
        lines.append(f"{name}: " + (f"най-голямо отклонение {worst * 1000:.1f} ms ({count} клипа)" if count
                                     else "няма клип, който да се провери сигурно"))
    lines.append(f"плъзгане за цялата програма: {abs(r.drift) * 1000:.1f} ms")
    return f"{head} Проверени клипове: {r.checked}, без сигурен резултат: {r.unsure}. Граница: 5 ms.", lines


def _tc(t, issue):
    return t.timecode(issue.time) if issue.time is not None else ""


def _length(x):
    s = round(float(x))
    return f"{s // 3600}:{s // 60 % 60:02d}:{s % 60:02d}"


def _rate(fps):
    return str(fps.numerator) if fps.denominator == 1 else f"{float(fps):.3f}".rstrip("0")
