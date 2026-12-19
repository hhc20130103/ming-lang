#!/usr/bin/env python3
# 明.ebnf 验证器 V1.0 —— Lark 加载文法 + Indenter 缩进块，全样例解析验收
import sys, os
sys.path.insert(0, os.path.dirname(__file__))
from lark import Lark
from lark.indenter import Indenter

class 明缩进(Indenter):
    NL_type = "_NL"; OPEN_PAREN_types = []; CLOSE_PAREN_types = []
    INDENT_type = "_INDENT"; DEDENT_type = "_DEDENT"; tab_len = 8

文 = open(os.path.join(os.path.dirname(__file__), "明.ebnf"), encoding="utf-8").read()
p = Lark(文, parser="lalr", start="start",
         postlex=明缩进(), lexer="contextual", propagate_positions=True)

def 验(路径):
    src = open(路径, encoding="utf-8").read()
    try:
        p.parse(src)
        return True, None
    except Exception as e:
        return False, f"{e}".splitlines()[0][:160]

if __name__ == "__main__":
    目 = sys.argv[1:] or [os.path.join(os.path.dirname(__file__), "..", "编译器", "全语句演示.ming")]
    全过 = True
    for f in 目:
        ok, err = 验(f)
        标 = "过" if ok else "败"
        print(f"[{标}] {os.path.basename(f)}" + ("" if ok else f"  ← {err}"))
        全过 &= ok
    sys.exit(0 if 全过 else 1)
