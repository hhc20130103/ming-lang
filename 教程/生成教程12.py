# -*- coding: utf-8 -*-
"""明语言教程 第12章 生成脚本 —— 复用第 5 章样式体系（闭包链与中端优化卷，对应 0.5）。"""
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

# ---------- 字体（与前两章一致） ----------
F = "/usr/share/fonts/truetype/chinese"
pdfmetrics.registerFont(TTFont("NotoSerifSC", "/usr/share/fonts/truetype/noto-serif-sc/NotoSerifSC-Regular.ttf"))
pdfmetrics.registerFont(TTFont("NotoSerifSC-B", "/usr/share/fonts/truetype/noto-serif-sc/NotoSerifSC-Bold.ttf"))
pdfmetrics.registerFont(TTFont("Sarasa", f"{F}/SarasaMonoSC-Regular.ttf"))

OUT_BODY = "/tmp/教程12_正文.pdf"
doc = SimpleDocTemplate(OUT_BODY, pagesize=A4,
                        leftMargin=20*mm, rightMargin=20*mm,
                        topMargin=18*mm, bottomMargin=22*mm,
                        title="明语言教程 第12章 闭包链与中端优化卷（V3.5/V3.6）", author="明语言项目")

# ---------- 级联调色板（与前两章同一套） ----------
PAGE_BG      = colors.HexColor('#fdfcfa')
HEADER_FILL  = colors.HexColor('#625737')
STRIPE       = colors.HexColor('#eeedec')
BORDER       = colors.HexColor('#dbd5c4')
ACCENT       = colors.HexColor('#96781b')
TEXT_PRIMARY = colors.HexColor('#242321')
TEXT_MUTED   = colors.HexColor('#8b8881')
CODE_BG      = STRIPE
KEY_BG       = colors.HexColor('#eef3e8')   # 要点盒底
WARN_BG      = colors.HexColor('#f7ece4')   # 警告盒底
KEY_HEAD     = colors.HexColor('#4a6b3a')
WARN_HEAD    = colors.HexColor('#a4552f')

from reportlab.lib.styles import ParagraphStyle
S = {
    "h1": ParagraphStyle("h1", fontName="NotoSerifSC-B", fontSize=16, leading=24,
                         textColor=HEADER_FILL, spaceBefore=14, spaceAfter=8),
    "h2": ParagraphStyle("h2", fontName="NotoSerifSC-B", fontSize=12.5, leading=19,
                         textColor=TEXT_PRIMARY, spaceBefore=10, spaceAfter=6),
    "body": ParagraphStyle("body", fontName="NotoSerifSC", fontSize=10.5, leading=17.5,
                           textColor=TEXT_PRIMARY, spaceAfter=7),
    "code": ParagraphStyle("code", fontName="Sarasa", fontSize=8.6, leading=13.2,
                           textColor=TEXT_PRIMARY),
    "boxh": ParagraphStyle("boxh", fontName="NotoSerifSC-B", fontSize=9.8, leading=14,
                           textColor=PAGE_BG),
    "boxb": ParagraphStyle("boxb", fontName="NotoSerifSC", fontSize=9.5, leading=15.5,
                           textColor=TEXT_PRIMARY),
}

def _box(story, head, body, bg, head_color):
    from reportlab.platypus import Table, TableStyle
    t = Table([[Paragraph(head, S["boxh"])], [Paragraph(body, S["boxb"])]],
              colWidths=[170*mm])
    t.setStyle(TableStyle([
        ("BACKGROUND", (0, 0), (0, 0), head_color),
        ("BACKGROUND", (0, 1), (0, 1), bg),
        ("LEFTPADDING", (0, 0), (-1, -1), 10), ("RIGHTPADDING", (0, 0), (-1, -1), 10),
        ("TOPPADDING", (0, 0), (-1, -1), 5), ("BOTTOMPADDING", (0, 0), (-1, -1), 6),
        ("BOX", (0, 0), (-1, -1), 0.5, BORDER),
    ]))
    story.append(t); story.append(Paragraph("", S["body"]))

def keybox(story, head, body): _box(story, "◆ " + head, body, KEY_BG, KEY_HEAD)
def warnbox(story, head, body): _box(story, "▲ " + head, body, WARN_BG, WARN_HEAD)
def okbox(story, head, body): _box(story, "✓ " + head, body, KEY_BG, KEY_HEAD)

def code(story, lines):
    from reportlab.platypus import Table, TableStyle
    html = "<br/>".join(l.replace("&", "&amp;").replace("<", "&lt;")
                         .replace(">", "&gt;").replace(" ", "&nbsp;") or "&nbsp;"
                        for l in lines)
    t = Table([[Paragraph(html, S["code"])]], colWidths=[170*mm])
    t.setStyle(TableStyle([
        ("BACKGROUND", (0, 0), (-1, -1), CODE_BG),
        ("LEFTPADDING", (0, 0), (-1, -1), 10), ("RIGHTPADDING", (0, 0), (-1, -1), 10),
        ("TOPPADDING", (0, 0), (-1, -1), 7), ("BOTTOMPADDING", (0, 0), (-1, -1), 7),
        ("LINEBEFORE", (0, 0), (0, -1), 2, ACCENT),
    ]))
    story.append(t); story.append(Paragraph("", S["body"]))

def table3(story, header, rows, widths):
    from reportlab.platypus import Table, TableStyle
    data = [[Paragraph(h, S["boxh"]) for h in header]]
    for r in rows:
        data.append([Paragraph(c, S["boxb"]) for c in r])
    t = Table(data, colWidths=widths, repeatRows=1)
    st = [("BACKGROUND", (0, 0), (-1, 0), HEADER_FILL),
          ("GRID", (0, 0), (-1, -1), 0.5, BORDER),
          ("LEFTPADDING", (0, 0), (-1, -1), 8), ("RIGHTPADDING", (0, 0), (-1, -1), 8),
          ("TOPPADDING", (0, 0), (-1, -1), 5), ("BOTTOMPADDING", (0, 0), (-1, -1), 5)]
    for i in range(2, len(data), 2):
        st.append(("BACKGROUND", (0, i), (-1, i), CODE_BG))
    t.setStyle(TableStyle(st))
    story.append(t); story.append(Paragraph("", S["body"]))

def h1(story, text): story.append(Paragraph(text, S["h1"]))
def h2(story, text): story.append(Paragraph(text, S["h2"]))
def p(story, text): story.append(Paragraph(text, S["body"]))

def on_page(canvas, doc_):
    canvas.saveState()
    canvas.setFont("Sarasa", 8)
    canvas.setFillColor(TEXT_MUTED)
    canvas.drawString(22*mm, 12*mm, "明语言教程 · 第 12 章 · 对应 0.5")
    canvas.drawRightString(A4[0]-22*mm, 12*mm, f"{doc_.page}")
    canvas.setStrokeColor(BORDER)
    canvas.setLineWidth(0.5)
    canvas.line(22*mm, 15.5*mm, A4[0]-22*mm, 15.5*mm)
    canvas.restoreState()

story = []
import 内容12
内容12.p = p; 内容12.h1 = h1; 内容12.h2 = h2
内容12.code = code; 内容12.keybox = keybox; 内容12.warnbox = warnbox; 内容12.okbox = okbox
内容12.table3 = table3
内容12.add(story)
doc.build(story, onFirstPage=on_page, onLaterPages=on_page)
print("第12章正文构建完成:", OUT_BODY)
