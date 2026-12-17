#!/usr/bin/env python3
"""Build a self-contained static documentation site from README.md and docs/*.md."""

import argparse
import html
import pathlib
import re
import shutil
import sys

DOCS = [
    ("features.html", "docs/FEATURES.md", "Features"),
    ("architecture.html", "docs/ARCHITECTURE.md", "Architecture"),
    ("config.html", "docs/CONFIG.md", "Config"),
    ("plugins.html", "docs/PLUGINS.md", "Plugins"),
    ("server.html", "docs/SERVER.md", "Server"),
    ("packs.html", "packs/README.md", "Packs"),
    ("packs/meko.html", "packs/meko/README.md", "Meko pack"),
    ("packs/browser.html", "packs/browser/README.md", "Browser pack"),
]

DOC_PAGES = {}
for _href, _rel, _label in DOCS:
    DOC_PAGES[_rel] = _href
    DOC_PAGES[_rel.rsplit("/", 1)[-1]] = _href

DOC_BLURB = {
    "Features": "Everything shaman does, and comparable features in other agents.",
    "Architecture": "How the pieces fit: binary layout, request flow, module boundaries and error handling.",
    "Config": "Every configuration file, environment variable and precedence rule.",
    "Plugins": "Hook into tool calls, prompts and permissions from Python or TypeScript.",
    "Server": "HTTP API served by `shaman serve`, and the endpoints the web UI uses.",
    "Packs": "Curated, opt-in integration bundles: MCP presets, shared memory, browser evidence and security hooks.",
    "Meko pack": "Shared governed memory across agents through shaman's automatic memory providers.",
    "Browser pack": "Playwright evidence loop by default; Chrome DevTools and Playwright MCP when you need live browser state.",
}

STYLE = """
:root{--bg:#05070a;--panel:#0c1117;--fg:#e8f3f6;--muted:#8aa0ab;--line:#17222c;--accent:#22e4f0;--accent-fg:#021014;--code:#0c1117;--quote:#0a1c22}
@media(prefers-color-scheme:light){:root:not([data-theme=dark]){--bg:#ffffff;--panel:#f5f7f9;--fg:#14181c;--muted:#66707a;--line:#e2e7ec;--accent:#0aa7b3;--accent-fg:#fff;--code:#f0f3f5;--quote:#e8f7f8}}
:root[data-theme=light]{--bg:#ffffff;--panel:#f5f7f9;--fg:#14181c;--muted:#66707a;--line:#e2e7ec;--accent:#0aa7b3;--accent-fg:#fff;--code:#f0f3f5;--quote:#e8f7f8}
:root[data-theme=dark]{--bg:#05070a;--panel:#0c1117;--fg:#e8f3f6;--muted:#8aa0ab;--line:#17222c;--accent:#22e4f0;--accent-fg:#021014;--code:#0c1117;--quote:#0a1c22}
:root[data-theme=halloween]{--bg:#0d0a0c;--panel:#171114;--fg:#f4e9dc;--muted:#a8958a;--line:#2a1d20;--accent:#ff8c1a;--accent-fg:#1a0d00;--code:#1c1418;--quote:#2a1608}
:root[data-theme=dracula]{--bg:#282a36;--panel:#21222c;--fg:#f8f8f2;--muted:#9aa0c0;--line:#3a3c4e;--accent:#50fa7b;--accent-fg:#282a36;--code:#1e1f29;--quote:#343746}
:root[data-theme=nord]{--bg:#2e3440;--panel:#292e39;--fg:#eceff4;--muted:#a3adc2;--line:#3b4252;--accent:#88c0d0;--accent-fg:#2e3440;--code:#272c36;--quote:#3b4252}
:root[data-theme=gruvbox]{--bg:#282828;--panel:#1d2021;--fg:#ebdbb2;--muted:#a89984;--line:#3c3836;--accent:#fe8019;--accent-fg:#1d2021;--code:#1d2021;--quote:#32302f}
:root[data-theme=solarized]{--bg:#002b36;--panel:#073642;--fg:#eee8d5;--muted:#93a1a1;--line:#0d4452;--accent:#268bd2;--accent-fg:#fdf6e3;--code:#01313d;--quote:#0a3d4a}
:root[data-theme=monokai]{--bg:#272822;--panel:#1e1f1c;--fg:#f8f8f2;--muted:#a59f85;--line:#3e3d32;--accent:#a6e22e;--accent-fg:#272822;--code:#1e1f1c;--quote:#3e3d32}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--fg);font:16px/1.65 system-ui,-apple-system,"Segoe UI",sans-serif;display:flex;min-height:100vh}
nav{width:250px;flex:0 0 250px;background:var(--panel);border-right:1px solid var(--line);padding:28px 20px;position:sticky;top:0;height:100vh;overflow-y:auto}
nav .brand{font-weight:700;font-size:18px;letter-spacing:-.02em;margin-bottom:4px}
nav .tag{color:var(--muted);font-size:13px;margin-bottom:22px}
nav a{display:block;padding:7px 10px;margin:0 -10px;border-radius:7px;color:var(--fg);text-decoration:none;font-size:14.5px}
nav a:hover{background:var(--line)}
nav a.on{background:var(--accent);color:var(--accent-fg)}
nav a.top{font-weight:600;margin-bottom:2px}
nav .navlabel{color:var(--muted);font-size:11.5px;text-transform:uppercase;letter-spacing:.09em;margin:20px 10px 6px}
.lede{color:var(--muted);font-size:1.08em;margin-top:-.4em}
.cards{display:grid;grid-template-columns:repeat(auto-fit,minmax(250px,1fr));gap:14px;margin-top:1.6em}
.card{display:block;padding:18px 20px;border:1px solid var(--line);border-radius:12px;background:var(--panel);text-decoration:none;color:inherit;transition:border-color .15s,transform .15s}
.card:hover{border-color:var(--accent);transform:translateY(-2px)}
.card h2{margin:0 0 6px;font-size:1.12em;border:0;padding:0}
.card p{margin:0;color:var(--muted);font-size:.94em;line-height:1.5}
main{flex:1;min-width:0;padding:48px 40px 96px;max-width:900px}
h1,h2,h3,h4{line-height:1.25;letter-spacing:-.02em;margin:1.6em 0 .6em}
h1{font-size:2.1em;margin-top:0;padding-bottom:.35em;border-bottom:1px solid var(--line)}
h2{font-size:1.5em;padding-bottom:.3em;border-bottom:1px solid var(--line)}
h3{font-size:1.18em}
p,ul,ol,table,pre{margin:0 0 1.05em}
a{color:var(--accent)}
a:visited{color:var(--accent)}
::selection{background:var(--accent);color:var(--accent-fg)}
ul,ol{padding-left:1.5em}
li{margin:.3em 0}
code{background:var(--code);padding:.15em .38em;border-radius:5px;font-size:.87em;font-family:ui-monospace,SFMono-Regular,Menlo,monospace}
pre{background:var(--code);border:1px solid var(--line);border-radius:10px;padding:15px 17px;overflow-x:auto}
pre code{background:none;padding:0;font-size:.86em;line-height:1.55}
table{border-collapse:collapse;width:100%;font-size:.94em;display:block;overflow-x:auto}
th,td{border:1px solid var(--line);padding:8px 12px;text-align:left;vertical-align:top}
th{background:var(--panel);font-weight:600}
tr:nth-child(2n) td{background:color-mix(in srgb,var(--panel) 45%,transparent)}
blockquote{margin:0 0 1.05em;padding:.5em 1em;border-left:3px solid var(--accent);background:var(--quote);color:var(--muted)}
hr{border:0;border-top:1px solid var(--line);margin:2em 0}
.anchor{color:var(--muted);text-decoration:none;opacity:0;margin-left:.35em;font-weight:400}
h2:hover .anchor,h3:hover .anchor{opacity:1}
footer{color:var(--muted);font-size:13px;margin-top:56px;padding-top:20px;border-top:1px solid var(--line)}
@media(max-width:820px){body{display:block}nav{width:auto;flex:none;height:auto;position:static;border-right:0;border-bottom:1px solid var(--line)}main{padding:28px 20px 64px}}
"""


def slug(text):
    s = re.sub(r"[^\w\s-]", "", text.lower())
    return re.sub(r"[\s_]+", "-", s).strip("-")


def inline(text):
    out = []
    i = 0
    while i < len(text):
        c = text[i]
        if c == "\\" and i + 1 < len(text):
            out.append(html.escape(text[i + 1]))
            i += 2
            continue
        if c == "`":
            j = text.find("`", i + 1)
            if j > i:
                out.append("<code>" + html.escape(text[i + 1 : j]) + "</code>")
                i = j + 1
                continue
        if text.startswith("**", i):
            j = text.find("**", i + 2)
            if j > i:
                out.append("<strong>" + inline(text[i + 2 : j]) + "</strong>")
                i = j + 2
                continue
        if c in "*_":
            j = text.find(c, i + 1)
            if j > i and j - i > 1:
                out.append("<em>" + inline(text[i + 1 : j]) + "</em>")
                i = j + 1
                continue
        if c == "[":
            m = re.match(r"\[([^\]]*)\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)", text[i:])
            if m:
                href = m.group(2)
                if not re.match(r"^[a-z]+://|^#|^mailto:", href):
                    if href.endswith(".md"):
                        href = DOC_PAGES.get(href) or DOC_PAGES.get(href.rsplit("/", 1)[-1]) or href[:-3] + ".html"
                out.append('<a href="%s">%s</a>' % (html.escape(href, quote=True), inline(m.group(1))))
                i += m.end()
                continue
        if c == "<" and re.match(r"<https?://[^>]+>", text[i:]):
            m = re.match(r"<(https?://[^>]+)>", text[i:])
            out.append('<a href="%s">%s</a>' % (m.group(1), html.escape(m.group(1))))
            i += m.end()
            continue
        out.append(html.escape(c))
        i += 1
    return "".join(out)


def cells(row):
    row = row.strip()
    if row.startswith("|"):
        row = row[1:]
    if row.endswith("|") and not row.endswith("\\|"):
        row = row[:-1]
    parts, buf, i = [], "", 0
    while i < len(row):
        if row[i] == "\\" and i + 1 < len(row):
            buf += row[i + 1]
            i += 2
            continue
        if row[i] == "|":
            parts.append(buf.strip())
            buf = ""
            i += 1
            continue
        buf += row[i]
        i += 1
    parts.append(buf.strip())
    return parts


def is_table_row(line):
    return line.lstrip().startswith("|") and line.strip().count("|") >= 1


def convert(text):
    lines = text.replace("\r\n", "\n").split("\n")
    out, i, n = [], 0, len(lines)
    while i < n:
        line = lines[i]
        stripped = line.strip()

        if not stripped:
            i += 1
            continue

        if stripped.startswith("```"):
            lang = stripped[3:].strip().split()[0] if stripped[3:].strip() else ""
            i += 1
            buf = []
            while i < n and not lines[i].strip().startswith("```"):
                buf.append(lines[i])
                i += 1
            i += 1
            cls = ' class="language-%s"' % html.escape(lang, quote=True) if lang else ""
            out.append("<pre><code%s>%s</code></pre>" % (cls, html.escape("\n".join(buf))))

        elif re.match(r"^#{1,6}\s", stripped):
            m = re.match(r"^(#{1,6})\s+(.*?)\s*#*$", stripped)
            level, body = len(m.group(1)), m.group(2)
            ident = slug(re.sub(r"[`*_\[\]]", "", body))
            out.append(
                '<h%d id="%s">%s<a class="anchor" href="#%s">#</a></h%d>'
                % (level, ident, inline(body), ident, level)
            )
            i += 1

        elif re.match(r"^(-{3,}|\*{3,}|_{3,})$", stripped):
            out.append("<hr>")
            i += 1

        elif stripped.startswith("> "):
            buf = []
            while i < n and lines[i].strip().startswith("> "):
                buf.append(lines[i].strip()[2:])
                i += 1
            out.append("<blockquote>%s</blockquote>" % inline(" ".join(buf)))

        elif is_table_row(line) and i + 1 < n and re.match(r"^\s*\|[\s:|-]+\|?\s*$", lines[i + 1]):
            head = cells(line)
            i += 2
            body = []
            while i < n and is_table_row(lines[i]):
                body.append(cells(lines[i]))
                i += 1
            t = ["<table><thead><tr>"]
            t += ["<th>%s</th>" % inline(c) for c in head]
            t.append("</tr></thead><tbody>")
            for row in body:
                t.append("<tr>" + "".join("<td>%s</td>" % inline(c) for c in row) + "</tr>")
            t.append("</tbody></table>")
            out.append("".join(t))

        elif re.match(r"^(?:[-*+]|\d+[.)])\s", stripped):
            ordered = bool(re.match(r"^\d+[.)]\s", stripped))
            tag = "ol" if ordered else "ul"
            items, cur = [], None
            while i < n:
                cur_line = lines[i]
                cur_strip = cur_line.strip()
                if not cur_strip:
                    if cur is None:
                        break
                    items.append(cur)
                    cur = None
                    i += 1
                    continue
                m = re.match(r"^(?:[-*+]|\d+[.)])\s+(.*)$", cur_strip)
                if m:
                    if cur is not None:
                        items.append(cur)
                    cur = m.group(1)
                    i += 1
                    continue
                if cur is not None and (cur_line.startswith(("  ", "\t")) or not re.match(r"^(?:[-*+]|\d+[.)])\s", cur_strip)):
                    cur += " " + cur_strip
                    i += 1
                    continue
                break
            if cur is not None:
                items.append(cur)
            out.append("<%s>%s</%s>" % (tag, "".join("<li>%s</li>" % inline(it) for it in items), tag))

        else:
            buf = []
            while i < n and lines[i].strip() and not re.match(r"^(#{1,6}\s|```|> )", lines[i].strip()) and not re.match(r"^(?:[-*+]|\d+[.)])\s", lines[i].strip()):
                raw = lines[i].rstrip()
                hard = len(raw) - len(raw.rstrip(" ")) >= 2
                buf.append(lines[i].strip() + ("<br>" if hard else ""))
                i += 1
            out.append("<p>%s</p>" % inline(" ".join(buf)))

    return "\n".join(out)


def page(title, body, current):
    prefix = "../" * current.count("/")  # subdir pages (packs/*.html) link up a level
    nav = ['<nav><div class="brand">shaman</div><div class="tag">a coding agent for your terminal</div>']
    for href, label in (("index.html", "Homepage"), ("docs.html", "Docs")):
        cls = "top on" if href == current else "top"
        nav.append('<a class="%s" href="%s%s">%s</a>' % (cls, prefix, href, html.escape(label)))
    nav.append('<div class="navlabel">Reference</div>')
    for href, _, label in DOCS:
        cls = " class=\"on\"" if href == current else ""
        nav.append('<a href="%s%s"%s>%s</a>' % (prefix, href, cls, html.escape(label)))
    nav.append("</nav>")
    css_href = prefix + "style.css?v=20261217"
    return (
        "<!doctype html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
        '<meta name="viewport" content="width=device-width,initial-scale=1">\n'
        "<title>%s - shaman</title>\n"
        '<link rel="stylesheet" href="%s">\n'
        "</head>\n<body>\n%s\n<main>\n%s\n"
        '<footer>shaman %s &middot; <a href="https://github.com/nikolas-chambers/shaman-cli">source</a></footer>\n'
        "</main>\n</body>\n</html>\n"
    ) % (html.escape(title), css_href, "\n".join(nav), body, "0.1.0")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=".")
    ap.add_argument("--out", required=True)
    args = ap.parse_args()

    src = pathlib.Path(args.src).resolve()
    out = pathlib.Path(args.out).resolve()
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)

    landing = src / "docs" / "index.html"
    if not landing.is_file():
        sys.exit("missing source: docs/index.html")
    shutil.copyfile(landing, out / "index.html")
    print("wrote", out / "index.html")

    assets = src / "docs" / "assets"
    if assets.is_dir():
        shutil.copytree(assets, out / "assets")
        n = sum(1 for _ in (out / "assets").rglob("*") if _.is_file())
        print("wrote", out / "assets", "(%d files)" % n)

    cards = "".join(
        '<a class="card" href="%s"><h2>%s</h2><p>%s</p></a>' % (href, html.escape(label), inline(DOC_BLURB[label]))
        for href, _, label in DOCS
    )
    (out / "docs.html").write_text(
        page("Docs", "<h1>Docs</h1><p class=\"lede\">Everything about building, configuring and extending shaman.</p>"
                     '<div class="cards">%s</div>' % cards, "docs.html"),
        encoding="utf-8",
    )
    print("wrote", out / "docs.html")

    for href, rel, label in DOCS:
        path = src / rel
        if not path.is_file():
            sys.exit("missing source: %s" % rel)
        target = out / href
        target.parent.mkdir(parents=True, exist_ok=True)
        body = convert(path.read_text(encoding="utf-8"))
        # Links to repo files outside the site tree (../sdk/..., ../examples/...): send them to GitHub.
        import posixpath
        base_dir = rel.rsplit("/", 1)[0] if "/" in rel else ""

        def to_github(m):
            raw = m.group(1)
            frag = "#" + raw.split("#", 1)[1] if "#" in raw else ""
            target = posixpath.normpath(posixpath.join(base_dir, raw.split("#", 1)[0]))
            return 'href="https://github.com/nikolas-chambers/shaman-cli/blob/main/%s%s"' % (target, frag)

        body = re.sub(r'href="(\.\./[^"]+)"', to_github, body)
        depth = href.count("/")
        if depth:  # prefix in-content links so packs/*.html resolves them from the site root
            pfx = "../" * depth
            body = re.sub(r'href="(?!https?://|#|mailto:|\.\./)([^"]+?\.html(?:#[^"]*)?)"',
                          lambda m: 'href="%s%s"' % (pfx, m.group(1)), body)
        target.write_text(page(label, body, href), encoding="utf-8")
        print("wrote", out / href)

    (out / "style.css").write_text(STYLE.lstrip(), encoding="utf-8")
    print("wrote", out / "style.css")


if __name__ == "__main__":
    main()
