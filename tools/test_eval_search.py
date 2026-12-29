#!/usr/bin/env python3
"""eval_search.py 的指标计算与语料过滤测试。"""

import tempfile
import unittest
from pathlib import Path

import eval_search as subject


class EvalSearchTest(unittest.TestCase):
    def test_rank_decodes_links_and_takes_first_hit(self):
        base = subject.BASE_URL
        urls = [base + "a.html", base + "genindex-%E6%9E%84.html", base + "library/re.html"]
        self.assertEqual(subject.rank_of(urls, ["library/re.html"]), 3)
        self.assertEqual(subject.rank_of(urls, ["genindex-构.html", "library/re.html"]), 2)
        self.assertIsNone(subject.rank_of(urls, ["none.html"]))

    def test_summarize(self):
        summary = subject.summarize([1, 2, 4, None])
        self.assertEqual(summary["hit@1"], 0.25)
        self.assertEqual(summary["hit@3"], 0.5)
        self.assertEqual(summary["hit@10"], 0.75)
        self.assertAlmostEqual(summary["mrr"], (1 + 0.5 + 0.25) / 4)
        with self.assertRaises(ValueError):
            subject.summarize([])

    def test_copy_corpus_excludes(self):
        with tempfile.TemporaryDirectory() as temp:
            source, target = Path(temp) / "s", Path(temp) / "t"
            for name in ("genindex-a.html", "library/re.html", "note.txt", "image.png"):
                (source / name).parent.mkdir(parents=True, exist_ok=True)
                (source / name).write_text("x", encoding="utf-8")
            subject.copy_corpus(source, target, ["genindex*"])
            kept = sorted(p.relative_to(target).as_posix() for p in target.rglob("*") if p.is_file())
            self.assertEqual(kept, ["library/re.html", "note.txt"])


if __name__ == "__main__":
    unittest.main()
