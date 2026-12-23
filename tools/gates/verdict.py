"""What every gate prints: green, grey and red items, each with a reason code."""


class Verdict:
    """Collects items. Grey means not run, unknown or unproved; it is never green."""

    def __init__(self):
        self.reds, self.greys, self.greens = {}, {}, {}

    def red(self, code, item, detail=""):
        self.reds.setdefault(code, {}).setdefault(str(item), detail)

    def grey(self, code, item, detail=""):
        self.greys.setdefault(code, {}).setdefault(str(item), detail)

    def green(self, code, count=1):
        self.greens[code] = self.greens.get(code, 0) + count

    def merge(self, other):
        for mine, theirs in ((self.reds, other.reds), (self.greys, other.greys)):
            for code, items in theirs.items():
                for item, detail in items.items():
                    mine.setdefault(code, {}).setdefault(item, detail)
        for code, count in other.greens.items():
            self.green(code, count)

    def show(self, out=print):
        for code, count in sorted(self.greens.items()):
            out(f"ok    {code} {count}")
        for word, group in (("grey", self.greys), ("RED", self.reds)):
            for code, items in sorted(group.items()):
                out(f"{word:<5} {code} {len(items)}")
                for item, detail in sorted(items.items()):
                    out(f"        {item}" + (f": {detail}" if detail else ""))
        reds, greys = (sum(len(v) for v in g.values()) for g in (self.reds, self.greys))
        out(f"{reds} red, {greys} grey, {sum(self.greens.values())} green")

    @property
    def code(self):
        return 1 if self.reds else 0
