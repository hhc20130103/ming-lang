# -*- coding: utf-8 -*-
"""明语言教程 第2章 生成脚本 —— 复用第 1 章样式体系。"""
import os
import sys

PDF_SKILL_DIR = "/home/z/my-project/skills/pdf"
sys.path.insert(0, os.path.join(PDF_SKILL_DIR, "scripts"))

from reportlab.lib.pagesizes import A4
from reportlab.lib import colors
from reportlab.lib.units import mm
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.platypus import SimpleDocTemplate, Paragraph

# ---------- 字体（与第 1 章一致） ----------
F = "/usr/share/fonts/truetype/chinese"
pdfmetrics.registerFont(TTFont("NotoSerifSC", "/usr/share/fonts/truetype/noto-serif-sc/NotoSerifSC-Regular.ttf"))
pdfmetrics.registerFont(TTFont("NotoSerifSC-B", "/usr/share/fonts/truetype/noto-serif-sc/NotoSerifSC-Bold.ttf"))
pdfmetrics.registerFont(TTFont("Sarasa", f"{F}/SarasaMonoSC-Regular.ttf"))

OUT_BODY = "/tmp/教程2_正文.pdf"

# ---------- 版式常量（与第 1 章同一套金棕） ----------
PAGE_BG = colors.HexColor('#625737')
TEXT_PRIMARY = colors.HexColor('#2b2417')
TEXT_MUTED = colors.HexColor('#8a7a5c')
BORDER = colors.HexColor('#e5ddc9')
CODE_BG = colors.HexColor('#f5f1e6')
BOX_BG = colors.HexColor('#625737')
WARN_BG = colors.HexColor('#f3e3d8')

doc = SimpleDocTemplate(OUT_BODY, pagesize=A4,
                        leftMargin=22*mm, rightMargin=22*mm,
                        topMargin=20*mm, bottomMargin=20*mm,
                        title="明语言教程 第2章 字符串与字节码（V0.5）")

avail = A4[0] - 44*mm

S = {
    "avail": avail,
    "code_bg": CODE_BG,
}
from reportlab.lib.styles import ParagraphStyle
S["h1"] = ParagraphStyle("h1", fontName="NotoSerifSC-B", fontSize=15, leading=22,
                         spaceBefore=16, spaceAfter=8, textColor=TEXT_PRIMARY)
S["h2"] = ParagraphStyle("h2", fontName="NotoSerifSC-B", fontSize=12, leading=18,
                         spaceBefore=12, spaceAfter=6, textColor=TEXT_PRIMARY)
S["body"] = ParagraphStyle("body", fontName="NotoSerifSC", fontSize=10.5, leading=17.5,
                           spaceAfter=7, textColor=TEXT_PRIMARY)
S["code_p"] = ParagraphStyle("code", fontName="Sarasa", fontSize=9, leading=13.5,
                             textColor=TEXT_PRIMARY)
S["meta"] = ParagraphStyle("meta", fontName="NotoSerifSC", fontSize=9, leading=13,
                           textColor=TEXT_MUTED)


def _box(story, head, body, bg, head_color):
    from reportlab.platypus import Table, TableStyle, Paragraph
    head_cell = head if isinstance(head, Paragraph) else Paragraph(head, S["meta"])
    rows = [[head_cell], [Paragraph(body, S["body"])]]
    t = Table(rows, colWidths=[avail - 6])
    t.setStyle(TableStyle([
        ("BACKGROUND", (0, 0), (0, 0), bg),
        ("BACKGROUND", (0, 1), (0, 1), colors.HexColor('#faf7ee')),
        ("BOX", (0, 0), (-1, -1), 0.8, BORDER),
        ("LEFTPADDING", (0, 0), (-1, -1), 10),
        ("RIGHTPADDING", (0, 0), (-1, -1), 10),
        ("TOPPADDING", (0, 0), (0, 0), 6),
        ("BOTTOMPADDING", (0, 0), (0, 0), 2),
        ("TOPPADDING", (0, 1), (0, 1), 4),
        ("BOTTOMPADDING", (0, 1), (0, 1), 8),
    ]))
    story.append(t)
    from reportlab.platypus import Spacer
    story.append(Spacer(1, 8))


def keybox(story, head, body):
    from reportlab.platypus import Paragraph
    _box(story, Paragraph(f'<font color="#ffffff"><b>{head}</b></font>', S["meta"]), body, BOX_BG, None)


def warnbox(story, head, body):
    from reportlab.platypus import Paragraph
    _box(story, Paragraph(f'<font color="#a7564f"><b>{head}</b></font>', S["meta"]), body, WARN_BG, None)


def code(story, lines):
    from reportlab.platypus import Table, TableStyle, Spacer, Paragraph
    rows = [[Paragraph(ln, S["code_p"])] for ln in lines]
    t = Table(rows, colWidths=[avail - 24], hAlign="CENTER")
    t.setStyle(TableStyle([
        ("BACKGROUND", (0, 0), (-1, -1), CODE_BG),
        ("LEFTPADDING", (0, 0), (-1, -1), 12),
        ("RIGHTPADDING", (0, 0), (-1, -1), 12),
        ("TOPPADDING", (0, 0), (0, -1), 1),
        ("BOTTOMPADDING", (0, 0), (0, -1), 1),
        ("TOPPADDING", (0, 0), (0, 0), 8),
        ("BOTTOMPADDING", (0, -1), (0, -1), 8),
    ]))
    story.append(t)
    story.append(Spacer(1, 8))


def table3(story, header, rows, widths):
    from reportlab.platypus import Table, TableStyle, Paragraph
    cw = [avail * x for x in widths]
    data = [[Paragraph(f"<b>{h}</b>", S["meta"]) for h in header]]
    for r in rows:
        data.append([Paragraph(c, S["body"]) for c in r])
    t = Table(data, colWidths=cw, hAlign="CENTER", repeatRows=1)
    t.setStyle(TableStyle([
        ("BACKGROUND", (0, 0), (-1, 0), CODE_BG),
        ("GRID", (0, 0), (-1, -1), 0.5, BORDER),
        ("VALIGN", (0, 0), (-1, -1), "TOP"),
        ("LEFTPADDING", (0, 0), (-1, -1), 8),
        ("RIGHTPADDING", (0, 0), (-1, -1), 8),
        ("TOPPADDING", (0, 0), (-1, -1), 5),
        ("BOTTOMPADDING", (0, 0), (-1, -1), 5),
    ]))
    story.append(t)
    from reportlab.platypus import Spacer
    story.append(Spacer(1, 8))


# 注入到内容模块（复用其 helpers，但 box/code/table 用本文件实现以保证样式一致）
import 内容2
内容2.S = S
内容2.code = code
内容2.keybox = keybox
内容2.warnbox = warnbox
内容2.table3 = table3
内容2.h1 = lambda story, text: story.append(Paragraph(text, S["h1"]))
内容2.h2 = lambda story, text: story.append(Paragraph(text, S["h2"]))
内容2.p = lambda story, text: story.append(Paragraph(text, S["body"]))


def on_page(canvas, doc_):
    canvas.saveState()
    canvas.setFont("Sarasa", 8)
    canvas.setFillColor(TEXT_MUTED)
    canvas.drawString(22*mm, 12*mm, "明语言教程 · 第 2 章 · 对应 V0.5")
    canvas.drawRightString(A4[0]-22*mm, 12*mm, f"{doc_.page}")
    canvas.setStrokeColor(BORDER)
    canvas.setLineWidth(0.5)
    canvas.line(22*mm, 15.5*mm, A4[0]-22*mm, 15.5*mm)
    canvas.restoreState()


story = []
内容2.add(story)
doc.build(story, onFirstPage=on_page, onLaterPages=on_page)
print("第2章正文构建完成:", OUT_BODY)
