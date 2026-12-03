#!/usr/bin/env python3
"""Generate the built-in compressed Japanese + common-symbols fallback header (BIZ UDPGothic 12pt).

Covers:
  - CJK Symbols & Punctuation (U+3000..U+303F)
  - Hiragana (U+3040..U+309F)
  - Katakana (U+30A0..U+30FF)
  - Fullwidth ASCII & Japanese Punctuation (U+FF01..U+FF65)
  - JIS X 0208 Level 1 Kanji (2,965 kanji)
  - 2010 Revised Joyo Kanji outside JIS-1 (~196 kanji) + common literary kanji
  - Common arrows, reference mark (※), math/set operators (⊃ etc.), circled numbers (①..⑳),
    box-drawing characters (─├└┬┘│ etc.), geometric shapes, and stars

Uses 2-bit anti-aliased Zopfli-compressed 8 KB groups for low peak RAM on ESP32-C3.
"""
import os
import subprocess
import sys

# Official 2010 revised Joyo Kanji (196 additions) + common Aozora Bunko / classic literary & kyujitai kanji not in JIS Level 1
EXTRA_KANJI = (
    "挨曖宛嵐畏萎椅彙茨咽淫唄鬱怨媛艶旺岡臆俺苛牙瓦楷潰諧崖蓋駭柿顎葛釜鎌韓玩伎亀毀畿臼嗅巾僅錦惧串窟熊詣憬稽隙桁拳鍵舷股虎錮勾梗喉乞傲駒頃痕沙挫采塞埼柵刹拶斬恣摯餌鹿𠮟叱嫉腫呪袖羞蹴憧拭尻芯腎須裾凄醒脊戚煎羨腺詮箋膳狙遡曾爽瘦踪捉遜汰唾堆戴誰旦綻緻酎貼嘲捗椎爪鶴諦溺填妬賭藤瞳頓貪丼那奈梨謎鍋匂虹捻罵剝剥箸氾汎阪斑眉膝肘阜訃蔽餅璧蔑哺蜂貌頰頬睦勃昧枕蜜冥麺冶弥闇喩湧妖瘍沃拉辣藍璃慄侶瞭瑠呂賂弄籠麓脇"
    "雹闡俚謳謠註撰擇澤濱邊學國體發變經總續讀歸氣舊廣實寫壽將戰點傳黨獨腦廢賣麥佛寶萬默藥譯豫來亂龍兩靈勞灣藝繪應櫻奧會畫壞懷樂勸觀關戲僞據舉狹曉區驅徑惠溪繼擊缺劍圈檢權獻縣險顯驗嚴恆鑛號黑濟碎齋劑雜參慘殘絲齒兒辭濕釋收從澁獸縱肅處敍獎燒稱證乘剩壤孃條淨疊讓釀囑觸寢愼眞盡圖粹醉穗隨髓樞數瀨聲齊靜攝竊專淺潛纖踐錢禪雙壯搜插巢爭瘦莊裝騷增憎臟藏贈卽屬墮對帶滯臺瀧單擔膽團彈斷癡遲晝蟲鑄著廳徵聽懲鎭轉燈當盜稻屆繩貳惱霸拜髮拔晚蠻祕瓶拂併辨辯鋪步豐沒飜滿彌藪與譽搖樣賴覽欄獵綠壘淚勵禮隸齡戀爐樓蠟"
    "佇俄俯倦倣儚凛凜叩吊吃吐呆呑呻咀嚼咆哮咽喘喚啼喋喧嗚嗟嘘嘯噛嚥囀囁訝呟咳嘲罵撥擲撫捏掴揉揃掻掠掬痙攣睨覗頷顎髭髷纏綻縫繋騙驚驟靡靄雫霞霜霧露"
    "抒囃訛謔鷓"
)


def build_intervals():
    cps = set()
    # JIS X 0208 Level 1 Kanji: ku 16..47 (EUC-JP 0xB0..0xCF)
    for ku in range(16, 48):
        for ten in range(1, 95):
            raw = bytes([ku + 0xA0, ten + 0xA0])
            try:
                cp = ord(raw.decode("euc_jp"))
                if 0x4E00 <= cp <= 0x9FFF:
                    cps.add(cp)
            except UnicodeDecodeError:
                pass

    # Add 2010 Joyo Kanji + extra literary kanji (BMP only)
    for ch in EXTRA_KANJI:
        cp = ord(ch)
        if cp <= 0xFFFF:
            cps.add(cp)

    # Kana, CJK punctuation, Fullwidth forms, and comprehensive Unicode special symbol blocks
    for start, end in [
        (0x2000, 0x206F),  # General Punctuation (— – ― … ‥ • † ‡ ‰ ′ ″ ※ ‼ ‽)
        (0x2070, 0x209F),  # Superscripts & Subscripts (ⁿ ² ³)
        (0x20A0, 0x20CF),  # Currency Symbols (€ £ ¥ ₩ ₹)
        (0x2100, 0x214F),  # Letterlike Symbols (℃ ℉ № ™ ℠ ℗ ℡ ℓ Ω)
        (0x2150, 0x218F),  # Number Forms (Ⅰ..Ⅻ ⅰ..ⅻ ½ ¼ ¾)
        (0x2190, 0x21FF),  # Arrows (← ↑ → ↓ ↔ ↕ ⇐ ⇒ ⇔)
        (0x2200, 0x22FF),  # Mathematical Operators (∀ ∂ ∃ ∈ ∑ √ ∞ ∧ ∨ ∩ ∪ ≠ ≡ ≤ ≥ ⊂ ⊃ ⊆ ⊇)
        (0x2460, 0x2473),  # Circled numbers (①..⑳)
        (0x24EA, 0x24EA),  # ⓪
        (0x2500, 0x257F),  # Box Drawing (─ │ ┌ ┐ └ ┘ ├ ┤ ┬ ┴ ┼ ━ ┃ ╋)
        (0x25A0, 0x25FF),  # Geometric Shapes (■ □ ▲ △ ▶ ▼ ▽ ◆ ◇ ○ ◎ ●)
        (0x2600, 0x26FF),  # Miscellaneous Symbols (☀ ☁ ☂ ★ ☆ ☎ ☑ ♠ ♥ ♦ ♣ ♪ ♫)
        (0x2700, 0x27BF),  # Dingbats (✓ ✔ ✕ ✖ ✗ ✦ ✧ ❖ ❶..❿)
        (0x3000, 0x303F),  # CJK symbols and punctuation
        (0x3040, 0x309F),  # Hiragana
        (0x30A0, 0x30FF),  # Katakana
        (0x3231, 0x3232),  # ㈱ ㈲
        (0x33A1, 0x33A1),  # ㎡
        (0xFF01, 0xFF65),  # Fullwidth ASCII & Japanese punctuation
    ]:
        cps.update(range(start, end + 1))

    sorted_cps = sorted(cps)
    intervals = []
    start = prev = sorted_cps[0]
    for cp in sorted_cps[1:]:
        if cp == prev + 1:
            prev = cp
        else:
            intervals.append((start, prev))
            start = prev = cp
    intervals.append((start, prev))
    return intervals, len(cps)


def main():
    scripts_dir = os.path.dirname(os.path.abspath(__file__))
    fontconvert = os.path.join(scripts_dir, "fontconvert.py")
    ttf = os.path.join(scripts_dir, "..", "builtinFonts", "source", "BIZUDPGothic", "BIZUDPGothic-Regular.ttf")
    out_path = os.path.join(scripts_dir, "..", "builtinFonts", "japanese_12_regular.h")

    intervals, total_cps = build_intervals()
    print(f"Generating japanese_12_regular.h ({total_cps} codepoints, {len(intervals)} intervals)...", file=sys.stderr)

    cmd = [
        sys.executable,
        fontconvert,
        "japanese_12_regular",
        "12",
        ttf,
        "--no-default-intervals",
        "--2bit",
        "--darken-aa",
        "--compress",
        "--zopfli",
        "--max-group-bytes",
        "8192",
    ]
    for start, end in intervals:
        cmd.extend(["--additional-intervals", f"0x{start:04X},0x{end:04X}"])

    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        sys.stderr.write(res.stderr)
        sys.exit(res.returncode)

    tmp_path = out_path + ".tmp"
    with open(tmp_path, "w", encoding="utf-8") as f:
        f.write(res.stdout)
    os.replace(tmp_path, out_path)
    print(f"Wrote {out_path} ({os.path.getsize(out_path):,} bytes text)", file=sys.stderr)


if __name__ == "__main__":
    main()
