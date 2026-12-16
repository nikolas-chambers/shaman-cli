#!/usr/bin/env python3
"""Regenerate models.json from the Models.dev catalog (https://models.dev/api.json).

Models.dev is the de-facto standard registry (same shape as LiteLLM's
model_prices_and_context_window.json): per-model context/output limits, cost
per 1M tokens, modalities, tool-calling. This script keeps only text,
tool-calling models on providers shaman knows, maps them to shaman provider
ids, and adds a per-class request timeout (opus/fable/pro & big reasoning:
600s, fast mini/flash/haiku/free tiers: 120s, otherwise 300s/180s by context).

`free` is flagged only for explicit free tiers, and never for the `opencode`
provider (its free models are rotating promotions that should not become
free-first defaults). Bedrock/Vertex entries are appended manually because
their id formats don't match Models.dev.

Usage: python3 refresh.py   # rewrites models.json next to this script
"""
import json
import os
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
URL = "https://models.dev/api.json"

MAP = {  # models.dev provider key -> shaman provider id
    'anthropic': 'anthropic', 'openai': 'openai', 'google': 'google', 'xai': 'xai',
    'deepseek': 'deepseek', 'mistral': 'mistral', 'groq': 'groq', 'perplexity': 'perplexity',
    'moonshotai': 'moonshot', 'opencode': 'opencode', 'openrouter': 'openrouter',
    'togetherai': 'together', 'fireworks-ai': 'fireworks', 'cerebras': 'cerebras',
    'deepinfra': 'deepinfra', 'zai': 'zai', 'nvidia': 'nvidia', 'huggingface': 'huggingface',
    'sambanova': 'sambanova',
}
BAD = ('embed', 'tts', 'transcribe', 'whisper', 'moderation', 'realtime', 'dall-e', 'sora', 'veo',
       'lyria', 'imagen', 'nano-banana', 'computer-use', 'deep-research', 'robotics', 'aqa', '-image', 'video', 'audio')
MANUAL = [
    {'provider': 'vertex', 'id': 'google/gemini-2.5-pro', 'timeout': 300},
    {'provider': 'vertex', 'id': 'google/gemini-2.5-flash', 'timeout': 180},
    {'provider': 'bedrock', 'id': 'openai.gpt-oss-120b-1:0', 'timeout': 180},
]


def timeout_for(mid, m):
    low = mid.lower()
    if 'opus' in low or 'fable' in low or low.endswith('-pro') or '-pro-' in low:
        return 600
    if m.get('reasoning') and ('max' in low or 'o3' in low or 'o4' in low):
        return 600
    if any(fast in low for fast in ('haiku', 'flash-lite', 'mini', 'nano', 'flash', '-free')):
        return 120
    return 300 if (m.get('limit') or {}).get('context', 0) >= 200_000 else 180


def main():
    req = urllib.request.Request(URL, headers={'User-Agent': 'shaman-model-db-refresh/1.0'})
    with urllib.request.urlopen(req, timeout=60) as r:
        src = json.loads(r.read())
    out = []
    for dev_key, pid in MAP.items():
        for mid, m in sorted(src.get(dev_key, {}).get('models', {}).items()):
            mods = m.get('modalities') or {}
            if m.get('status') == 'deprecated':
                continue
            if 'text' not in (mods.get('output') or []) or not m.get('tool_call'):
                continue
            if any(b in mid.lower() for b in BAD):
                continue
            lim = m.get('limit') or {}
            if not lim.get('context'):
                continue
            e = {'provider': pid, 'id': mid}
            if m.get('name') and m['name'] != mid:
                e['name'] = m['name']
            e['context'] = lim['context']
            if lim.get('output'):
                e['output'] = lim['output']
            cost = m.get('cost') or {}
            ci, co = cost.get('input'), cost.get('output')
            explicit_free = mid.lower().endswith('-free') or ':free' in mid or '-free-' in mid
            if isinstance(ci, (int, float)) and isinstance(co, (int, float)) and not (ci == 0 and co == 0):
                e['cost'] = {'input': ci, 'output': co}
            elif (ci == 0 and co == 0) or explicit_free:
                if pid != 'opencode':  # rotating Zen promos must not become free-first defaults
                    e['free'] = True
            if isinstance(cost.get('cache_read'), (int, float)) and cost['cache_read'] > 0:
                e.setdefault('cost', {'input': ci, 'output': co} if isinstance(ci, (int, float)) else {})['cacheRead'] = cost['cache_read']
            if m.get('temperature') is False:
                e['supportsTemperature'] = False
            if m.get('reasoning') is False:
                e['supportsReasoning'] = False
            if m.get('structured_output') is False:
                e['supportsStructuredOutput'] = False
            if 'image' in (mods.get('input') or []):
                e['vision'] = True
            e['timeout'] = timeout_for(mid, m)
            out.append(e)
    out += MANUAL
    out.sort(key=lambda e: (e['provider'], e['id']))
    path = os.path.join(HERE, 'models.json')
    with open(path, 'w') as f:
        json.dump(out, f, indent=1)
        f.write('\n')
    print(f"{len(out)} entries -> {path}")


if __name__ == '__main__':
    main()
