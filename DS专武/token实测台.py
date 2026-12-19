#!/usr/bin/env python3
# token 实测台 V1.0（0.5.7 · 2026-11-15）—— 明 vs Python 喂四家 tokenizer 对拍
# 数据文件：/tmp/四家tok/{DS,GLM,QWEN}.json + tiktoken.model（Kimi）+ pat_str 见 tokenization_kimi.py
# 铁律：如实记账，输赢都记，不拿一家吹四家
import os, sys, base64

T = "/tmp/四家tok"
对 = [
('打印("你好，世界")', 'print("你好，世界")'),
('半径 = 5\n面积 = 半径 乘 半径 乘 3.14\n打印(面积)', 'radius = 5\narea = radius * radius * 3.14\nprint(area)'),
('函数 平方(n)：\n    返回 n 乘 n\n打印(平方(9))', 'def square(n):\n    return n * n\nprint(square(9))'),
('函数 阶乘(n)：\n    若 n ≤ 1：\n        返回 1\n    返回 n 乘 阶乘(n - 1)\n打印(阶乘(10))', 'def fact(n):\n    if n <= 1:\n        return 1\n    return n * fact(n - 1)\nprint(fact(10))'),
('分 = 85\n若 分 大于等于 60：\n    打印("及格")\n否则：\n    打印("不及格")', 'score = 85\nif score >= 60:\n    print("及格")\nelse:\n    print("不及格")'),
('计 = 0\n当 计 < 10：\n    计 = 计 + 1\n打印(计)', 'count = 0\nwhile count < 10:\n    count = count + 1\nprint(count)'),
('和 = 0\n遍历 x 于 [1, 2, 3, 4, 5]：\n    和 = 和 + x\n打印(和)', 'total = 0\nfor x in [1, 2, 3, 4, 5]:\n    total = total + x\nprint(total)'),
('r = [10, 20, 30]\n打印(r[0] 加 r[2])', 'r = [10, 20, 30]\nprint(r[0] + r[2])'),
('年龄 = {"小明": 12, "小红": 11}\n打印(年龄["小明"])', 'ages = {"小明": 12, "小红": 11}\nprint(ages["小明"])'),
('名字 = "明"\n问好 = 名字 加 "语言"\n打印(问好)', 'name = "明"\ngreet = name + "语言"\nprint(greet)'),
('甲 = 100\n乙 = 甲 除以 7\n打印(乙)', '甲 = 100\n乙 = 甲 / 7\nprint(乙)'),
('遍历 i 于 范围(1, 4)：\n    遍历 j 于 范围(1, 4)：\n        打印(i 乘 j)', 'for i in range(1, 4):\n    for j in range(1, 4):\n        print(i * j)'),
('函数 体积(长, 宽, 高)：\n    返回 长 乘 宽 乘 高\n打印(体积(2, 3, 4))', 'def volume(l, w, h):\n    return l * w * h\nprint(volume(2, 3, 4))'),
('r = [1]\n追加(r, 2)\n追加(r, 3)\n打印(长度(r))', 'r = [1]\nr.append(2)\nr.append(3)\nprint(len(r))'),
('分 = 75\n若 分 大于等于 90：\n    打印("优")\n否则 若 分 大于等于 60：\n    打印("中")\n否则：\n    打印("差")', 's = 75\nif s >= 90:\n    print("优")\nelif s >= 60:\n    print("中")\nelse:\n    print("差")'),
('打印((1 大于 2) 且 (3 大于 2))', 'print((1 > 2) and (3 > 2))'),
('总 = 0\n遍历 x 于 [3, -1, 4, 1, 5]：\n    若 x 大于 0：\n        总 = 总 + x\n打印(总)', 'total = 0\nfor x in [3, -1, 4, 1, 5]:\n    if x > 0:\n        total = total + x\nprint(total)'),
('词 = "明语言"\n打印(长度(词))', 'word = "明语言"\nprint(len(word))'),
('甲 = 0\n乙 = 1\n遍历 i 于 范围(10)：\n    丙 = 甲 加 乙\n    甲 = 乙\n    乙 = 丙\n打印(甲)', 'a = 0\nb = 1\nfor i in range(10):\n    c = a + b\n    a = b\n    b = c\nprint(a)'),
('函数 均值(数表)：\n    和 = 0\n    遍历 x 于 数表：\n        和 = 和 加 x\n    返回 和 除以 长度(数表)\n成绩 = [90, 85, 78, 92]\n打印(均值(成绩))', 'def mean(nums):\n    total = 0\n    for x in nums:\n        total = total + x\n    return total / len(nums)\nscores = [90, 85, 78, 92]\nprint(mean(scores))'),
]

from tokenizers import Tokenizer

器箱 = {}
for 名 in ("DS", "GLM", "QWEN"):
    器箱[名] = Tokenizer.from_file(f"{T}/{名}.json")

try:
    import tiktoken
    pat = "|".join([
        r"""[\p{Han}]+""",
        r"""[^\r\n\p{L}\p{N}]?[\p{Lu}\p{Lt}\p{Lm}\p{Lo}\p{M}&&[^\p{Han}]]*[\p{Ll}\p{Lm}\p{Lo}\p{M}&&[^\p{Han}]]+(?i:'s|'t|'re|'ve|'m|'ll|'d)?""",
        r"""[^\r\n\p{L}\p{N}]?[\p{Lu}\p{Lt}\p{Lm}\p{Lo}\p{M}&&[^\p{Han}]]+[\p{Ll}\p{Lm}\p{Lo}\p{M}&&[^\p{Han}]]*(?i:'s|'t|'re|'ve|'m|'ll|'d)?""",
        r"""\p{N}{1,3}""",
        r""" ?[^\s\p{L}\p{N}]+[\r\n]*""",
        r"""\s*[\r\n]+""",
        r"""\s+(?!\S)""",
        r"""\s+""",
    ])
    ranks = {}
    with open(f"{T}/tiktoken.model", "rb") as f:
        for ln in f:
            b, r = ln.split()
            ranks[base64.b64decode(b)] = int(r)
    器箱["KIMI"] = tiktoken.Encoding(name="kimi", pat_str=pat, mergeable_ranks=ranks,
                                     special_tokens={})
except Exception as e:
    print("KIMI 加载失败（跳过）：", e)

def 计(器, 文):
    if hasattr(器, "encode_ordinary"):
        return len(器.encode_ordinary(文))
    return len(器.encode(文).ids)

明符 = sum(len(a) for a, b in 对); Py符 = sum(len(b) for a, b in 对)
print(f"20 任务对：明 {明符} 字符 vs Py {Py符} 字符\n")
print(f"{'家':<5} {'明tok':>7} {'PyTok':>7} {'差%':>7} {'明胜局':>6}")
结果 = {}
for 名, 器 in 器箱.items():
    m总 = p总 = 0; 胜 = 0
    per = []
    for a, b in 对:
        m, p = 计(器, a), 计(器, b)
        per.append((m, p)); m总 += m; p总 += p
        if m < p: 胜 += 1
        elif m == p: 胜 += 0.5
    结果[名] = per
    print(f"{名:<5} {m总:>7} {p总:>7} {(m总-p总)/p总*100:>+6.1f}% {胜:>4.1f}/20")

print("\n每任务明-Py差（正=明省token）：")
print(f"{'#':<3}{'DS':>4}{'GLM':>5}{'QWEN':>5}{'KIMI':>5}   任务首词")
for i, (a, b) in enumerate(对):
    行 = f"{i+1:<3}"
    for 名 in 器箱:
        m, p = 结果[名][i]
        行 += f"{m-p:>5}"
    print(行, "  ", a.splitlines()[0][:14])
