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
        "rendered-fades": "Pro Tools е записал фейдовете като отделни клипове",
        "left-out": "Звукови файлове, които не са използвани",
        "mixed-already": "Имаше само видео, затова говор, музика и ефекти не могат да се разделят. Целият звук е леко почистен и "
                         "докаран до нужната сила",
        "picture-short": "Картината свършва преди звука (в секунди). Файловете са дълги колкото звука",
        "nothing-to-hear": "Във филма няма звук за изнасяне", "no-mux": "Новият звук не можа да се сложи върху картината, ползвай WAV файла",
        "speed-changed": "И кадрите са различни: видеото може да е забързано или забавено. Поискай видео със скоростта на монтажа",
        "open-mics": "Микрофони, които са по-тихи, докато говори само друг (брой, секунди). Линиите са върху клиповете",
        "rates-differ": "AAF и видеото са с различна честота на кадрите. Проверката на синхрона показва дали съвпадат",
        "video-variable": "Честотата на кадрите във видеото се мени, приета е за постоянна",
        "rate-changed": "Кадрите са сменени за телевизия, движението може да е по-неравно. Най-добре е експорт от монтажа на нужната честота",
        "hdr": "Картината е HDR и не е преобразувана за телевизия. Поискай експорт с нужните кадри",
        "no-tv-picture": "Филмът за телевизия не можа да се направи, ползвай WAV файла",
        "out-silence": "Пълна тишина насред сцена", "out-clicks": "Щракване на срязано място",
        "out-mono": "Тук звукът отслабва много в моно", "hard-line": "Репликата може да не се чува добре, над останалото е само с (LU)"}

GRADE = {"pass": "Минава", "warn": "Провери", "fail": "Не минава", "info": "Не е проверено"}


def _checks(made):
    """(status, what, numbers) for each check of the finished files."""
    out = []
    for c in made.checks:
        v, numbers = c.values, ""
        if c.code == "tv-loudness":
            what, numbers = f"{v['place']}: сила {v['target']:.0f} LUFS ±0,2", f"{v['own']:.1f} LUFS, втори измервател (ffmpeg) {v['other']:.1f}"
        elif c.code == "tv-peak":
            what, numbers = f"{v['place']}: най-висок връх до {v['limit']:.0f} dBTP", f"{v['own']:.1f} dBTP, втори измервател {v['other']:.1f}"
        elif c.code == "web-loudness":
            what = f"YouTube: сила {v['target']:.0f} LUFS"
            why = " По-силно би искало твърде много ограничаване." if v["target"] < -14 else ""
            numbers = f"{v['own']:.1f} LUFS, втори измервател {v['other']:.1f}. Ограничаване до {v['limiting']:.1f} dB.{why}"
        elif c.code == "web-peak":
            what, numbers = "YouTube: връх до -1 dBTP", f"{v['own']:.1f} dBTP" + (" след AAC" if v["coded"] else ", без видео няма AAC за мерене")
        elif c.code == "speech-level":
            what, numbers = "Говор спрямо целия филм", f"говорът е {v['speech']:.1f} LUFS, разлика {v['gap']:+.1f} LU (граница 5)"
        elif c.code == "range":
            what, numbers = "Разлика тихо-силно (LRA)", f"{v['own']:.1f} LU (над 15 е трудно за вкъщи)"
        elif c.code == "stems":
            what = "Отделните писти дават целия микс"
            numbers = f"остатък {v['full']:.0f} dB, за DME {v['dme']:.0f} dB" if v else "няма отделни писти: звукът дойде смесен"
        elif c.code == "no-narrator":
            what = "В DME няма диктор"
            numbers = f"остатък {v['own']:.0f} dB" if v else "не е намерен диктор. Ако има, сложи клиповете му в Narration"
        elif c.code == "length":
            what, numbers = "Дължина и начало като картината", _length(v["seconds"]) + (f", различни: {v['wrong']}" if v["wrong"] else "")
        elif c.code == "out-sync":
            what = "Синхрон на готовия файл"
            numbers = "звукът на монтажиста не съвпада с видеото, виж горе" if v.get("before") else \
                f"най-голямо отклонение {v['worst']:.1f} ms на {v['count']} места (граница 5)" if v else "няма с какво да се сравни"
        else:
            what = {"clipping": "Без прегряване", "silence": "Без пълна тишина насред сцена", "clicks": "Без щраквания на срязванията",
                    "mono": "Звучи и в моно", "words": "Репликите стоят над музиката и ефектите"}[c.code]
            n = v["count"]
            numbers = f"{n} места, виж списъка" if n else ""
        out.append((c.status, what, numbers))
    order = {"fail": 0, "warn": 1, "info": 2, "pass": 3}
    return sorted(out, key=lambda x: order[x[0]])


def _made(made, timeline):
    import os
    e = html.escape
    m = made.mix
    out = ["<h2>Готовите файлове</h2>"]
    names = {"VIDEO": "Филмът с новия звук, за YouTube", "TVVIDEO": f"Филмът за {made.place.name}", "TV": f"Микс за {made.place.name}", "WEB": "Микс за YouTube", "DX": "Говор без диктор", "MX": "Музика",
             "FX": "Ефекти", "VO": "Диктор", "DME": "Всичко без диктор, за чужбина", "CUES": "Списък на музиката"}
    out.append("<table>" + "".join(f"<tr><td>{names[k]}<td>{e(os.path.relpath(made.files[k], made.folder))}</tr>"
                                   for k in names if k in made.files) + "</table>")
    out.append("<h2>Проверка на готовите файлове</h2><table>" + "".join(
        f"<tr><td class={'error' if s == 'fail' else 'warn' if s == 'warn' else 'note' if s == 'info' else 'ok'}>{GRADE[s]}<td>{e(what)}<td>{e(n)}</tr>"
        for s, what, n in _checks(made)) + "</table>")
    lines = []
    for key, text_ in (("MX", "Музиката под речта е свалена с около {:.0f} dB"), ("FX", "Ефектите под речта са свалени с около {:.0f} dB"),
                       ("DME", "Всичко под диктора е свалено с около {:.0f} dB")):
        if m.lowered.get(key, 0) >= 0.5:
            lines.append(text_.format(m.lowered[key]))
    if lines:
        out += ["<h2>Микс</h2>", _list(lines)]
    if made.cues:
        out.append("<h2>Музика</h2><table><tr><th>Начало<th>Край<th>Дължина<th>Какво</tr>" + "".join(
            f"<tr><td>{a}<td>{b}<td>{n}<td>{e(title)}</tr>" for _, a, b, n, title, _ in made.cues[:60]) + "</table>")
    return out


STYLE = """body{font:16px/1.5 "Segoe UI",sans-serif;max-width:900px;margin:32px auto;padding:0 20px;color:#222}
h1{font-size:26px}h2{font-size:19px;margin-top:28px}table{border-collapse:collapse;width:100%}
td,th{border-bottom:1px solid #ddd;padding:6px 10px 6px 0;text-align:left;vertical-align:top}
.error{color:#b3261e;font-weight:600}.note{color:#666}.warn{color:#9a5b00;font-weight:600}.ok{color:#1d7a3a}"""


def write(timeline, sync, path, speech=None, made=None):
    e = html.escape
    drop = " drop-frame" if timeline.drop else ""
    files = len({s.media for _, c in timeline.clips() for s in c.sources})
    counts = summary(timeline)
    facts = [f"Програма: {timeline.application or 'неизвестна'}",
             f"Начало {timeline.timecode(0)}, дължина {_length(timeline.length)}, {_rate(timeline.fps)} кадъра{drop}",
             f"Писти: {len(timeline.tracks)}, клипове: {sum(counts.values())}, файлове: {files}",
             "Подредени като: " + ", ".join(f"{ROLE_BG[r]} {counts[r]}" for r in ROLES if counts[r])]
    out = [f"<!doctype html><html lang=bg><meta charset=utf-8><title>Doc Post: {e(timeline.name)}</title>",
           f"<style>{STYLE}</style><h1>Doc Post: {e(timeline.name)}</h1>", _list(facts)]
    if made and made.files:
        out += _made(made, timeline)
    out.append("<h2>Синхрон на това, което дойде</h2>")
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
    mixed = "Миксът е направен по измервания. Изслушай го, преди да го предадеш. " if made and made.files else "Миксът не е правен. "
    if mixed and made and made.files:
        done = "Всяко решение е линия за сила в сесията и може да се мести. "
    out.append(f"<p class=note>{done}{mixed}Оригиналната подредба е в сесията, заглушена.</p></html>")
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
        lines.append("За сравнение: папка Listen, файлове „1 before“ и „2 after“, еднакво силни")
    return lines


def _recordings(s):
    rows = []
    for role, name, channel, f in s.regions:
        fixed = [x for x in (f"брум {f.hum:.0f} Hz" if f.hum else "", f"щраквания: {f.clicks}" if f.clicks else "",
                             f"записът е прегрял на {f.clipped} места, това не се поправя" if f.clipped > 2 else "",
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
