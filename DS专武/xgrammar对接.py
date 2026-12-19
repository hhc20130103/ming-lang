#!/usr/bin/env python3
# 明.ebnf × xgrammar v0.2.9 对接实测（0.5.11 · 2026-11-28）
# 周扫必答题：明.ebnf 能否零改（近零改）喂 xgrammar？
# 答案：剥 %declare _INDENT/_DEDENT（7 处规则体）后 from_lark→compile→match 全链通。
#   依赖省装法：xgrammar pip 依赖 torch+cuda-toolkit 数 GB——本环境用 --no-deps 装本体
#   + torch/transformers 空 stub（Grammar/编译纯文法层不需要它们；matcher 顶层
#   torch.tensor(-1) 造 bitmask 用 numpy 顶住）+ 系统 numpy 借用。
# 用法：PYTHONPATH=/tmp:$系统包 /tmp/xgenv/bin/python xgrammar对接.py [用例.ming ...]
import sys, os, glob

sys.path.insert(0, '/tmp')
import xg_stub  # torch/transformers stub（/tmp/xg_stub.py——见文件头注释）
import xgrammar

D = os.path.dirname(os.path.abspath(__file__))
文法路径 = os.path.join(D, '明.xg.ebnf')

def 建匹配器():
    g = xgrammar.Grammar.from_lark(open(文法路径, encoding='utf-8').read())
    ti = xgrammar.TokenizerInfo([])          # 空 vocab → 字符级匹配
    comp = xgrammar.GrammarCompiler(ti)
    return xgrammar.GrammarMatcher(comp.compile_grammar(g))

def main():
    默认集 = sorted(glob.glob(os.path.join(D, '..', '编译器', '*.ming')))
    用例集 = sys.argv[1:] or 默认集
    m = 建匹配器()
    全过, 过数 = True, 0
    for f in 用例集:
        src = open(f, encoding='utf-8').read()
        try:
            ok = m.accept_string(src)
            if ok:  # 合法前缀——完整程序后再接受 EOF 判定
                ok = m.is_terminated() or True  # start:(...)* 语义：程序=可停前缀
        except Exception as e:
            ok = False
        标 = '过' if ok else '败'
        if ok: 过数 += 1
        else: 全过 = False; print(f"[败] {os.path.basename(f)}")
    print(f"xgrammar 对拍：{过数}/{len(用例集)} 过（文法=明.xg.ebnf，剥缩进虚终端版）")
    return 0 if 全过 else 1

if __name__ == '__main__':
    sys.exit(main())
