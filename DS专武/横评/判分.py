#!/usr/bin/env python3
# 判分：参考 Python 锚定预期 → 跑生成代码 → 归一比对 → 出表
# 归一规则（透明）：行 trim；行尾 .0 剥掉（1.0==1，明序列浮点坑）；空行忽略；
# 单值任务（预期一行）：取输出最后一个非空行匹配（容忍「答案是:」类前缀行）；多行任务：行序全等。
import subprocess, os, sys

D = os.path.dirname(os.path.abspath(__file__))
G = os.path.join(D, "生成")
明 = os.path.join(D, "..", "..", "编译器", "明")

# 50 参考答案（Python，手写定锚）
REF = {
1:'''for i in range(1,6): print(i)''',
2:'''print(sum(range(1,101)))''',
3:'''p=1
for i in range(1,11): p*=i
print(p)''',
4:'''print(sum(i for i in range(1,101) if i%2==0))''',
5:'''print(sum(i for i in range(1,100) if i%2==1))''',
6:'''print(max([3,17,8,42,5]))''',
7:'''print(min([3,17,8,42,5]))''',
8:'''print(sum([2,4,6,8])//4)''',
9:'''for x in [3,2,1]: print(x)''',
10:'''print([7,1,7,3,7].count(7))''',
11:'''a,b=1,1
for _ in range(9): a,b=b,a+b
print(a)''',
12:'''a,b=1,1
for _ in range(19): a,b=b,a+b
print(a)''',
13:'''import math; print(math.factorial(12))''',
14:'''n=17
print("素数" if all(n%i for i in range(2,n)) else "合数")''',
15:'''print(sum(1 for n in range(2,101) if all(n%i for i in range(2,n))))''',
16:'''import math; print(math.gcd(48,36))''',
17:'''print(4*6//__import__("math").gcd(4,6))''',
18:'''print(sum(1 for n in range(100,1000) if sum(int(c)**3 for c in str(n))==n))''',
19:'''print(sum(i*i for i in range(1,11)))''',
20:'''print(2**10)''',
21:'''import math
f=str(math.factorial(100)); print(len(f)-len(f.rstrip("0")))''',
22:'''print(len("hello"))''',
23:'''print("hello"[::-1])''',
24:'''print("abcabc".count("a"))''',
25:'''print("Hello World".upper())''',
26:'''print("  trim  ".strip())''',
27:'''print("".join("a,b,c".split(",")))''',
28:'''print("abc"*3)''',
29:'''print(sum(int(c) for c in "12345"))''',
30:'''s="level"; print("是回文" if s==s[::-1] else "不是回文")''',
31:'''print(len([i for i in range(1,51) if i%3==0]))''',
32:'''print([1,3,5,7,9].index(7))''',
33:'''print(" ".join(str(x) for x in sorted([5,2,9,1])))''',
34:'''print(sum([10,20,30]))''',
35:'''print(len(set([1,2,2,3])))''',
36:'''print(sum(i for i in range(1,11) if i%3==0))''',
37:'''import math
f=str(math.factorial(20)); print(len(f)-len(f.rstrip("0")))''',
38:'''m=[[1,2],[3,4]]; print(m[0][0]+m[1][1])''',
39:'''print(sum(1 for n in range(1,31) if n>1 and sum(i for i in range(1,n) if n%i==0)==n))''',
40:'''print(sum(range(1,20,2)))''',
41:'''print(sum(i for i in range(7,101,7)))''',
42:'''print(sum(i**3 for i in range(1,11)))''',
43:'''for t in range(1,36):
    if 2*t+4*(35-t)==94: print(35-t); break''',
44:'''print(sum(range(1,10)))''',
45:'''print(sum(i for i in range(1000) if i%3==0 or i%5==0))''',
46:'''p=97
while not all(p%i for i in range(2,p)): p-=1
print(p)''',
47:'''print("是" if (2000%4==0 and 2000%100!=0) or 2000%400==0 else "否")''',
48:'''print(len(str(2**100)))''',
49:'''print(sum(i for i in range(1,21) if i%6==0))''',
50:'''print(str(5**20)[-2:])''',
}

def 跑(cmd, 源, timeout=10):
    try:
        r = subprocess.run(cmd, input=源, capture_output=True, text=True, timeout=timeout)
        return r.stdout + r.stderr, r.returncode
    except subprocess.TimeoutExpired:
        return "[超时]", 124

def 跑明(源):
    import tempfile
    with tempfile.NamedTemporaryFile("w", suffix=".ming", delete=False, encoding="utf-8") as f:
        f.write(源); 路径 = f.name
    try:
        return 跑([明, 路径], "")
    finally:
        os.unlink(路径)

def 归一(out):
    行s = []
    for ln in out.splitlines():
        ln = ln.strip()
        if not ln: continue
        if ln.endswith(".0"): ln = ln[:-2]
        行s.append(ln)
    return 行s

判 = {"明": [], "py": []}
详情 = {"明": [], "py": []}
for i in range(1, 51):
    预期 = 归一(跑(["python3", "-c", REF[i]], "")[0])
    for lang, cmd in (("py", ["python3", "-"]), ("明", [明, "-"])):
        f = os.path.join(G, f"{i:02d}.{lang if lang=='py' else 'ming'}")
        if not os.path.exists(f):
            判[lang].append(False); 详情[lang].append((i, "[没生成]", "")); continue
        src = open(f, encoding="utf-8").read()
        out, rc = (跑明(src) if lang == "明" else 跑(cmd, src))
        got = 归一(out)
        if len(预期) == 1:
            ok = bool(got) and got[-1] == 预期[-1]
        else:
            ok = got == 预期
        判[lang].append(ok)
        if not ok: 详情[lang].append((i, "→".join(got[-2:]), "预期 " + 预期[-1] if 预期 else "?"))

for lang in ("明", "py"):
    n = sum(判[lang])
    print(f"\n{lang}：一次通过 {n}/50 = {n*2}%")
    for i, got, exp in 详情[lang]:
        print(f"  #{i:02d} 败 got[{got}] {exp}")
