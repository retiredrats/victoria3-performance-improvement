#!/usr/bin/env python3
"""Create a standalone, local-only Workshop inventory. No playset or asset uploads."""
import argparse
from html import escape
from pathlib import Path

from workshop import VERSION, WORKSHOP, catalog, inventory

LABELS = {'goods': '商品与生产', 'pop_needs': '人口需求', 'ai': 'AI', 'construction': '建造',
          'population': '人口', 'script': '脚本', 'events': '事件', 'map_data': '地图', 'gui': '界面'}
STATES = {'match': '版本符合', 'other': '版本不同', 'unknown': '声明不明', 'error': '解析失败'}


def render(report):
    mods = report['mods'] + [dict(name='目录 ' + e['folder'], game=e['error'], areas=[], declared='error',
                                  dependencies=[]) for e in report['errors']]
    mods.sort(key=lambda m: (list(STATES).index(m['declared']), m['name'].casefold()))
    rows = []
    for m in mods:
        areas = m['areas']
        tags = ''.join(f'<span>{LABELS[a]}</span>' for a in areas) or '—'
        title = escape(m['name'])
        dependencies = escape(' · '.join(m['dependencies']))
        note = '<small>需要 ' + dependencies + '</small>' if dependencies else ''
        state = m['declared']
        rows.append(f'<tr data-status="{state}" data-areas="{" ".join(areas)}"><td>{title}{note}</td>'
                    f'<td class="{state}">{STATES[state]}<small>{escape(m["game"]) or "—"}</small></td><td>{tags}</td></tr>')
    filters = ''.join(f'<option value="{v}">{label} ({report["areas"].get(v, 0)})</option>' for v, label in LABELS.items())
    states = ''.join(f'<option value="{key}">{value}</option>' for key, value in STATES.items())
    stats = ''.join(f'<div><strong>{sum(m["declared"] == key for m in mods)}</strong>{value}</div>'
                    for key, value in STATES.items())
    return f'''<!doctype html><html lang="zh-CN"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'">
<title>Victoria 3 · 本机工坊清单</title>
<style>
*{{box-sizing:border-box}}body{{margin:0;background:#f7f6f0;color:#192f30;font:15px/1.6 system-ui}}
main{{max-width:1080px;margin:auto;padding:38px 5%}}header{{color:#256259;font:600 13px ui-monospace,monospace;letter-spacing:1px}}
h1{{font:600 clamp(27px,4vw,40px) Georgia,serif;margin:14px 0 8px}}p,small{{color:#586760}}
section{{display:grid;grid-template-columns:repeat(4,1fr);gap:1em;border-block:1px solid #c6cec5;padding:16px 0;margin:24px 0}}
strong{{font:500 32px Georgia,serif;display:block}}nav{{display:flex;gap:10px;align-items:center;flex-wrap:wrap}}
input,select{{font:inherit;background:#fff;color:inherit;border:1px solid #c6cec5;border-radius:6px;padding:9px;min-width:0}}
input{{flex:1;min-width:170px}}output{{font-variant-numeric:tabular-nums}}table{{margin-top:16px;width:100%;table-layout:fixed;border-spacing:0}}
th,td{{text-align:left;vertical-align:top;padding:13px 6px;overflow-wrap:anywhere;border-bottom:1px solid #d8dfd6}}
th{{position:sticky;top:0;background:#19473f;color:white;font-size:13px}}th:first-child{{width:39%}}th:nth-child(2){{width:20%}}
small{{display:block;font:12px/1.7 system-ui}}span{{display:inline-block;padding:2px 7px;background:#e1eae2;margin:2px;font-size:13px;border-radius:4px}}
.match{{color:#096652}}.other,.error{{color:#934718}}.unknown{{color:#526068}}
@media(max-width:560px){{main{{padding:24px 3%}}td{{font-size:13px}}section{{grid-template-columns:1fr 1fr}}nav input{{flex-basis:100%}}}}
</style>
<main><header>VICTORIA 3 &nbsp; / &nbsp; {VERSION} &nbsp; / &nbsp; APPLE SILICON</header>
<h1>本机工坊清单 · {len(mods)} 项</h1>
<p>按模组声明检查游戏版本，按目录标出可能影响的系统。版本符合只代表作者声明覆盖 {VERSION}。实际兼容性需要用同一存档和加载顺序对照测试。各系统可以重叠。</p>
<section>{stats}</section>
<nav><input id="q" type="search" aria-label="搜索" placeholder="搜索模组名称或依赖"><select id="state" aria-label="版本"><option value="">全部版本</option>{states}</select>
<select id="area" aria-label="系统"><option value="">全部系统</option>{filters}</select><output id="num">{len(mods)} 项</output></nav>
<table><thead><tr><th>模组与声明的依赖</th><th>游戏版本</th><th>涉及的系统</th></tr></thead><tbody>{''.join(rows)}</tbody></table>
<p>此文件仅保存扫描时的本机清单。未列出系统的模组仍可能修改其他内容。请勿将私人清单随补丁提交。</p></main>
<script>
const get=id=>document.getElementById(id);
function filter(){{
 let visible=0;
 for(const row of document.querySelectorAll('tbody tr')){{
   row.hidden=!!((get('state').value && row.dataset.status!==get('state').value) ||
     (get('area').value && !row.dataset.areas.split(' ').includes(get('area').value)) ||
     !row.cells[0].textContent.toLowerCase().includes(get('q').value.trim().toLowerCase()));
   if(!row.hidden)visible++;
 }}
 get('num').textContent=visible+' 项';
}}
document.querySelector('nav').addEventListener('input',filter);
</script></html>'''


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path, help='new HTML file')
    parser.add_argument('--workshop', type=Path, default=WORKSHOP)
    args = parser.parse_args()
    if not args.workshop.is_dir():
        parser.error('Workshop directory not found')
    page = render(inventory(*catalog(args.workshop)))
    with args.output.open('x', encoding='utf-8') as file:
        file.write(page)
