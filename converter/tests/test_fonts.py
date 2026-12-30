"""Which characters each font is exported with (fonts.font_chars)."""
import json
import os
import sys
import unittest

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from spire_convert import fonts, s3p, texture  # noqa: E402

LANGS = {"eng", "deu", "jpn", "pol", "rus", "zhs"}


class FontChars(unittest.TestCase):
    def test_main_font_gets_chosen_and_native_names(self):
        got = fonts.font_chars("fonts/kreon_regular.ttf", "abc", {"eng"}, LANGS)
        self.assertTrue(set("abc") <= set(got))
        self.assertIn("ü", got)  # Türkçe
        self.assertIn("日", got)

    def test_language_font_not_chosen_gets_native_names_only(self):
        got = fonts.font_chars("fonts/jpn/NotoSansCJKjp-Regular.otf", "abcxyz", {"eng"}, LANGS)
        self.assertIn("日", got)
        self.assertNotIn("x", got)

    def test_language_font_chosen_gets_its_characters(self):
        got = fonts.font_chars("fonts/jpn/NotoSansCJKjp-Regular.otf", "abcxyz", {"jpn"}, LANGS)
        self.assertIn("x", got)

    def test_polish_uses_the_russian_folder(self):
        got = fonts.font_chars("fonts/rus/FiraSansExtraCondensed-Regular.ttf", "ąęł", {"pol"}, LANGS)
        self.assertIn("ł", got)

    def test_language_font_gets_only_its_language(self):
        by_lang = {"jpn": "\u65e5\u672c", "zhs": "\u4e2d\u6587\u8fd9"}
        got = fonts.font_chars("fonts/zhs/SourceHanSerifSC-Bold.otf", "x\u65e5\u672c\u4e2d\u6587\u8fd9",
                               {"jpn", "zhs"}, LANGS, by_lang)
        self.assertIn("\u8fd9", got)
        self.assertNotIn("x", got)

    def test_all_characters(self):
        self.assertIsNone(fonts.font_chars("fonts/kreon_regular.ttf", None, {"eng"}, LANGS))


class EastAsianPages(unittest.TestCase):
    def test_commonest_characters_come_first_in_one_channel(self):
        # 100 glyphs of 60 px: glyph i + 1 is chr(0x4e00 + i), the last the commonest
        n, size = 100, 60
        page = np.zeros((size * 10, size * 10, 4), dtype=np.uint8)
        glyphs = []
        for i in range(n):
            x, y = (i % 10) * size, (i // 10) * size
            page[y + 2:y + size - 2, x + 2:x + size - 2] = (200, 180, 60, 190)
            glyphs.append([i + 1, 0, x + 2.5, y + 2.5, size - 5, size - 5, 0, 0, 1, 1, 48])
        info = {"glyphs": glyphs, "cmap": [[0x4e00 + i, i + 1] for i in range(n)], "pages": 1}
        ranks = {chr(0x4e00 + i): n - 1 - i for i in range(n)}
        out = fonts.payloads("fonts/zhs/x.otf", info, [page], ranks)
        meta = json.loads(out[-1][2])
        where = {g[0]: g[1] for g in meta["glyphs"]}
        self.assertEqual(where[n], 0)
        self.assertEqual(where[1], len(meta["pages"]) - 1)
        self.assertGreater(len(meta["pages"]), 1)
        self.assertEqual(meta["page_sizes"][0], [512, 512])
        t = s3p.parse_texture_payload(out[0][2])
        self.assertEqual(t["format"], texture.FMT_BC4)
        self.assertEqual(sum(len(lv) for lv in t["levels"]), 512 * 512 // 2)
        px = texture.decode_console(texture.ConsoleTexture(t["format"], t["width"], t["height"], t["width"], t["height"], t["levels"]))
        g = next(g for g in meta["glyphs"] if g[0] == n)
        at = px[int(g[3]) + 20, int(g[2]) + 20]
        self.assertTrue((at == at[0]).all())
        self.assertAlmostEqual(int(at[0]), 180, delta=3)  # the median

    def test_other_fonts_keep_their_four_channels(self):
        page = np.full((64, 64, 4), 90, dtype=np.uint8)
        info = {"glyphs": [[1, 0, 4, 4, 20, 20, 0, 0, 1, 1, 9]], "cmap": [[65, 1]], "pages": 1}
        t = s3p.parse_texture_payload(fonts.payloads("fonts/kreon_bold.ttf", info, [page])[0][2])
        self.assertEqual(t["format"], texture.FMT_ARGB8)

    def test_font_language(self):
        self.assertEqual(fonts.font_language("fonts/zht/a.otf"), "zht")
        self.assertIsNone(fonts.font_language("fonts/kreon_bold.ttf"))


if __name__ == "__main__":
    unittest.main()
