#!/usr/bin/env python3
"""Small browser evidence check built on Playwright (Python).

Opens a URL in a fresh headless Chromium context, waits for the page to
settle, optionally waits for a selector / expected text, captures a
screenshot, and prints one JSON result object. Console/page errors, failed
requests, HTTP >= 400 responses, or a missing expectation make the exit
code non-zero. Page content is treated as untrusted data: only a short
text excerpt is returned, and no cookies/credentials are printed.

Requires the `playwright` package (and its browsers) to be installed for
the current Python, or use your project's existing Playwright test setup.
"""
import argparse
import json
import sys


def main() -> int:
    p = argparse.ArgumentParser(description="browser-check: load a page, assert, screenshot, report JSON evidence")
    p.add_argument("url")
    p.add_argument("--out-dir", default="browser-evidence")
    p.add_argument("--width", type=int, default=1280)
    p.add_argument("--height", type=int, default=800)
    p.add_argument("--timeout-ms", type=int, default=30000)
    p.add_argument("--wait-for", help="CSS selector that must become visible")
    p.add_argument("--expect-text", help="text that must appear in the page body")
    p.add_argument("--full-page", action="store_true")
    p.add_argument("--ignore-https-errors", action="store_true")
    a = p.parse_args()

    if not (a.url.startswith("http://") or a.url.startswith("https://")):
        print(json.dumps({"ok": False, "error": "url must start with http:// or https://"}))
        return 2

    try:
        from playwright.sync_api import sync_playwright
    except Exception as exc:  # pragma: no cover - exercised by --help/manual runs
        print(json.dumps({
            "ok": False,
            "error": f"playwright is not available for this Python ({exc})",
            "hint": "install the project's Playwright setup, e.g. `python3 -m pip install playwright && python3 -m playwright install chromium`, or use the playwright MCP preset",
        }))
        return 2

    import os
    os.makedirs(a.out_dir, exist_ok=True)
    screenshot = os.path.join(a.out_dir, "browser.png")
    console_errors = []
    failed_requests = []
    result = {"ok": False, "url": a.url, "screenshot": screenshot}
    try:
        with sync_playwright() as pw:
            browser = pw.chromium.launch(headless=True)
            context = browser.new_context(
                viewport={"width": a.width, "height": a.height},
                ignore_https_errors=a.ignore_https_errors,
            )
            page = context.new_page()
            page.on("console", lambda m: console_errors.append(m.text) if m.type == "error" else None)
            page.on("pageerror", lambda e: console_errors.append(str(e)))
            page.on("requestfailed", lambda r: failed_requests.append(f"{r.method} {r.url}: {r.failure}"))
            page.on("response", lambda r: failed_requests.append(f"{r.status} {r.url}") if r.status >= 400 else None)
            page.goto(a.url, wait_until="networkidle", timeout=a.timeout_ms)
            if a.wait_for:
                page.wait_for_selector(a.wait_for, state="visible", timeout=a.timeout_ms)
            body_text = ""
            try:
                body_text = page.locator("body").inner_text(timeout=5000) or ""
            except Exception:
                body_text = ""
            page.screenshot(path=screenshot, full_page=a.full_page)
            result.update({
                "title": page.title(),
                "final_url": page.url,
                "text_excerpt": " ".join(body_text.split())[:2000],
                "console_errors": console_errors[:20],
                "failed_requests": failed_requests[:20],
            })
            if a.expect_text:
                result["expect_text_found"] = a.expect_text in body_text
            browser.close()
    except Exception as exc:
        result.update({"error": str(exc), "console_errors": console_errors, "failed_requests": failed_requests})
        print(json.dumps(result))
        return 1

    ok = not console_errors and not failed_requests and result.get("expect_text_found", True)
    result["ok"] = ok
    print(json.dumps(result))
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
