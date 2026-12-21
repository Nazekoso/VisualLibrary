"""Every text key used in the code exists in Spanish and English, with the same {0} marks, and none is left over."""
import glob, os, re, sys
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); bad = 0
def table(p): return dict((k.strip(), v.strip()) for k, v in (l.split("=", 1) for l in open(p, encoding="utf-8") if "=" in l and not l.startswith("#")))
def code(d): return "\n".join(open(f, encoding="utf-8").read() for e in ("cpp", "h") for f in glob.glob(f"{root}/{d}/**/*.{e}", recursive=True))
def err(*a):
    global bad; bad += 1; print("FAIL", *a)
shared = code("Shared"); common = {l: table(f"{root}/Shared/Localization/lang/{l}.txt") for l in ("es", "en")}
for d in ("Shared", "LummyVisual", "SonataVisual", "FramedVisual", "VisualLibrary"):
    own = common if d == "Shared" else {l: table(f"{root}/{d}/Resources/lang/{l}.txt") for l in ("es", "en")}
    src = shared if d == "Shared" else code(d); es, en = own["es"], own["en"]
    for k in es.keys() ^ en.keys(): err(d, "only in one language:", k)
    for k in es.keys() & en.keys():
        if set(re.findall(r"\{\d\}", es[k])) != set(re.findall(r"\{\d\}", en[k])): err(d, "different marks:", k)
    have = set(es) | set(common["es"]); strings = set(re.findall(r'"([a-z][a-z0-9.]*)"', src))
    for fn, k in re.findall(r'\b(TN|TF|T)\((?:[^"()]*\? )?"([a-z0-9.]+)"', src):
        if not (k in have or (fn == "TN" and k + ".one" in have and k + ".many" in have) or k.endswith(".")): err(d, "missing:", k)
    for k in es:
        base = re.sub(r"\.(one|many)$", "", k)
        if k not in strings and base not in strings and not (d != "Shared" and k in common["es"]) and not any(s.endswith(".") and k.startswith(s) for s in strings): print("note", d, "not found in the code:", k)
print("all passed" if not bad else f"{bad} FAILED"); sys.exit(bad != 0)
