# -*- coding: utf-8 -*-
"""明语言教程 第1章 生成脚本 —— ReportLab 正文 + Playwright 封面合并。"""
import os
import sys

PDF_SKILL_DIR = "/home/z/my-project/skills/pdf"
sys.path.insert(0, os.path.join(PDF_SKILL_DIR, "scripts"))

from reportlab.lib.pagesizes import A4
from reportlab.lib import colors
from reportlab.lib.units import mm
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.lib.styles import ParagraphStyle
from reportlab.platypus import (SimpleDocTemplate, Paragraph, Spacer)

# ---------- 字体 ----------
F = "/usr/share/fonts/truetype/chinese"
pdfmetrics.registerFont(TTFont("SerifSC", f"{F}/LiberationSerif-Regular.ttf"))  # 占位，下面换
pdfmetrics.registerFont(TTFont("NotoSerifSC", "/usr/share/fonts/truetype/noto-serif-sc/NotoSerifSC-Regular.ttf"))
pdfmetrics.registerFont(TTFont("NotoSerifSC-B", "/usr/share/fonts/truetype/noto-serif-sc/NotoSerifSC-Bold.ttf"))
pdfmetrics.registerFont(TTFont("Sarasa", f"{F}/SarasaMonoSC-Regular.ttf"))
pdfmetrics.registerFont(TTFont("Sarasa-B", f"{F}/SarasaMonoSC-Bold.ttf"))

# ---------- 级联调色板（palette.cascade 输出） ----------
PAGE_BG      = colors.HexColor('#fdfcfa')
HEADER_FILL  = colors.HexColor('#625737')
STRIPE       = colors.HexColor('#eeedec')
BORDER       = colors.HexColor('#dbd5c4')
ACCENT       = colors.HexColor('#96781b')
TEXT_PRIMARY = colors.HexColor('#242321')
TEXT_MUTED   = colors.HexColor('#8b8881')
SEM_INFO     = colors.HexColor('#577594')
SEM_WARNING  = colors.HexColor('#927b4e')
CODE_BG      = colors.HexColor('#f4f3f0')

# ---------- 文档 ----------
OUT_BODY = "/tmp/教程_正文.pdf"
doc = SimpleDocTemplate(OUT_BODY, pagesize=A4,
                        leftMargin=22*mm, rightMargin=22*mm,
                        topMargin=20*mm, bottomMargin=20*mm,
                        title="明语言教程 第1章 初识明语言", author="明语言项目")
avail = doc.width

# ---------- 样式 ----------
S = {
    "avail": avail,
    "page_bg": PAGE_BG, "header_fill": HEADER_FILL, "stripe": STRIPE,
    "border": BORDER, "accent": ACCENT, "card_bg": colors.HexColor('#f1efe9'), "warn": SEM_WARNING,
    "sem_info": SEM_INFO, "sem_warning": SEM_WARNING, "code_bg": CODE_BG,
    "h1": ParagraphStyle("h1", fontName="NotoSerifSC-B", fontSize=17, leading=24,
                         textColor=HEADER_FILL, spaceBefore=16, spaceAfter=8),
    "h2": ParagraphStyle("h2", fontName="NotoSerifSC-B", fontSize=13.5, leading=20,
                         textColor=TEXT_PRIMARY, spaceBefore=12, spaceAfter=6),
    "body": ParagraphStyle("body", fontName="NotoSerifSC", fontSize=10.5, leading=17.5,
                           textColor=TEXT_PRIMARY, spaceAfter=7, firstLineIndent=0),
    "code_p": ParagraphStyle("code", fontName="Sarasa", fontSize=8.8, leading=13,
                             textColor=TEXT_PRIMARY),
    "th_p": ParagraphStyle("th", fontName="NotoSerifSC-B", fontSize=9.5, leading=13,
                           textColor=PAGE_BG, alignment=1),
    "td_p": ParagraphStyle("td", fontName="NotoSerifSC", fontSize=9.5, leading=13.5,
                           textColor=TEXT_PRIMARY),
    "box_head": ParagraphStyle("bh", fontName="NotoSerifSC-B", fontSize=10, leading=14,
                               textColor=PAGE_BG),
    "box_head_w": ParagraphStyle("bhw", fontName="NotoSerifSC-B", fontSize=10, leading=14,
                                 textColor=colors.HexColor('#a7564f')),
    "box_body": ParagraphStyle("bb", fontName="NotoSerifSC", fontSize=9.8, leading=15.5,
                               textColor=TEXT_PRIMARY),
    "meta": ParagraphStyle("meta", fontName="NotoSerifSC", fontSize=9, leading=13,
                           textColor=TEXT_MUTED),
}

# 页脚：章节名 + 页码
def on_page(canvas, doc_):
    canvas.saveState()
    canvas.setFont("Sarasa", 8)
    canvas.setFillColor(TEXT_MUTED)
    canvas.drawString(22*mm, 12*mm, "明语言教程 · 第 1 章 · 对应 V3.6")
    canvas.drawRightString(A4[0]-22*mm, 12*mm, f"{doc_.page}")
    canvas.setStrokeColor(BORDER)
    canvas.setLineWidth(0.5)
    canvas.line(22*mm, 15.5*mm, A4[0]-22*mm, 15.5*mm)
    canvas.restoreState()


story = []

# 章首导读
story.append(Paragraph("本章内容", S["h1"]))
import 内容_上, 内容_中, 内容_下
内容_上.S = S
内容_下.S = S   # 术语/习题表格用同一套样式
内容_上.add(story)
内容_中.add(story)
内容_下.add(story)

doc.build(story, onFirstPage=on_page, onLaterPages=on_page)
print("正文构建完成:", OUT_BODY)
