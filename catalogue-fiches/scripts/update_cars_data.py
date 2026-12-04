#!/usr/bin/env python3
# 04/12/2026 16:30 - Ajout du catalogue complet cars/all.txt (une ligne par voiture), lu par le HUD une seule fois au demarrage
# 29/11/2026 15:20 - Creation : robot de mise a jour des fiches voitures Gr.1 a Gr.4
#                    (site officiel gran-turismo.com + BoP GT Engine) pour le HUD
"""
Construit une fiche texte par voiture Gr.1 a Gr.4, nommee <code voiture>.txt,
lue par le HUD a l'entree en piste.

Sources :
  - site officiel gran-turismo.com (liste des voitures) : code voiture du jeu
    (identique au carCode de la telemetrie), groupe, transmission, regimes de
    puissance max et de couple max. Valeurs d'origine, hors BoP.
  - gt-engine.com (pages "Specs" Gr.1 a Gr.4) : puissance et poids sous BoP
    pour les 3 types de circuits (haute / moyenne / basse vitesse) et
    repartition des masses avant/arriere.

Utilisation : python3 scripts/update_cars_data.py <dossier de sortie>
N'utilise que la bibliotheque standard de Python (rien a installer).
"""

import html.parser
import re
import sys
import time
import unicodedata
import urllib.request
from pathlib import Path

USER_AGENT = "GT7-Extended-Dashboard-bot (+https://github.com/alainvtr/esp32-gt7-dashboard)"

OFFICIAL_BASE = "https://www.gran-turismo.com"
OFFICIAL_LIST = OFFICIAL_BASE + "/us/gt7/carlist/"
GTENGINE_PAGE = "https://gt-engine.com/gt7/cars/gr{g}/gr{g}-01-specs.html"
GROUPS = ("1", "2", "3", "4")
BOP_TYPES = ("h", "m", "l")  # haute, moyenne, basse vitesse

# Noms GT Engine qui ne se rapprochent pas automatiquement du nom officiel.
# Valeur = code voiture officiel, ou None pour ignorer la ligne.
NAME_OVERRIDES = {
    "M3 GT3 '11": "1904",                          # nom officiel : "M3 GT '11"
    "RX-Vision GT3 Concept Stealth Model": None,   # simple livree, pas de fiche officielle
}

# Garde-fous : en dessous, on considere qu'un site a change et on n'ecrit rien.
MIN_OFFICIAL_CARS = 100
MIN_MATCH_RATIO = 0.90


def fetch(url):
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    for attempt in range(3):
        try:
            with urllib.request.urlopen(req, timeout=60) as resp:
                return resp.read().decode("utf-8")
        except Exception as exc:  # reseau capricieux : 3 essais
            if attempt == 2:
                raise RuntimeError(f"echec du telechargement de {url} : {exc}")
            time.sleep(5)


def norm(name):
    """Cle de comparaison des noms : sans accents, minuscules, lettres et chiffres seuls."""
    s = unicodedata.normalize("NFKD", name).encode("ascii", "ignore").decode().lower()
    s = s.replace("group 5", "").replace("edition", "")
    s = re.sub(r"\bgr\.?\s?(\d)\b", r"gr\1", s)
    return re.sub(r"[^a-z0-9]", "", s)


def rpm(text):
    """'693 HP / 9200 rpm' -> 9200 (accepte '10,000 rpm')."""
    m = re.search(r"/\s*([\d,]+)\s*rpm", text or "")
    return int(m.group(1).replace(",", "")) if m else 0


# ---------------------------------------------------------------------------
# Site officiel
# ---------------------------------------------------------------------------
def load_official():
    page = fetch(OFFICIAL_LIST)
    m = re.search(r'src="([^"]*/assets/index-[\w-]+\.js)"', page)
    if not m:
        raise RuntimeError("site officiel : script principal introuvable")
    index_js = fetch(OFFICIAL_BASE + m.group(1))
    m2 = re.search(r"cars\.us-[\w-]+\.js", index_js)
    if not m2:
        raise RuntimeError("site officiel : fichier des voitures introuvable")
    assets = m.group(1).rsplit("/", 1)[0]
    bundle = fetch(OFFICIAL_BASE + assets + "/" + m2.group(0))

    # Format : car3352:{cle:`texte`,cle:nombre,...} (lu par expressions regulieres,
    # le fichier JavaScript n'est jamais execute)
    cars = {}
    for cm in re.finditer(r"car(\d+):\{([^{}]*)\}", bundle):
        fields = {}
        for fm in re.finditer(r"(\w+):(?:`([^`]*)`|([-\d.]+))", cm.group(2)):
            fields[fm.group(1)] = fm.group(2) if fm.group(2) is not None else fm.group(3)
        grp = re.fullmatch(r"Gr\.([1-4])", fields.get("carClass", ""))
        if not grp:
            continue
        cars[cm.group(1)] = {
            "id": cm.group(1),
            "grp": grp.group(1),
            "name": fields.get("nameShort", ""),
            "dt": fields.get("driveTrain", ""),
            "rpm_pwr": rpm(fields.get("maxPower")),
            "rpm_trq": rpm(fields.get("maxTorque")),
        }
    if len(cars) < MIN_OFFICIAL_CARS:
        raise RuntimeError(f"site officiel : seulement {len(cars)} voitures Gr.1-4 lues")
    return cars


# ---------------------------------------------------------------------------
# GT Engine
# ---------------------------------------------------------------------------
class TableParser(html.parser.HTMLParser):
    """Recupere les tableaux dont l'id est demande : entete (avec colspan) et lignes."""

    def __init__(self, wanted_ids):
        super().__init__(convert_charrefs=True)
        self.wanted = set(wanted_ids)
        self.tables = {}
        self.current = None   # id du tableau en cours
        self.depth = 0        # tableaux imbriques
        self.section = None   # thead / tbody
        self.row = None
        self.cell = None
        self.colspan = 1

    def handle_starttag(self, tag, attrs):
        a = dict(attrs)
        if tag == "table":
            if self.current:
                self.depth += 1
            elif a.get("id") in self.wanted:
                self.current = a["id"]
                self.depth = 0
                self.tables[self.current] = {"head": [], "body": []}
        if not self.current or self.depth:
            return
        if tag in ("thead", "tbody"):
            self.section = tag
        elif tag == "tr":
            self.row = []
        elif tag in ("td", "th") and self.row is not None:
            self.cell = []
            try:
                self.colspan = max(1, int(a.get("colspan", "1")))
            except ValueError:
                self.colspan = 1

    def handle_endtag(self, tag):
        if not self.current:
            return
        if tag == "table":
            if self.depth:
                self.depth -= 1
            else:
                self.current = None
            return
        if self.depth:
            return
        if tag in ("td", "th") and self.cell is not None:
            text = re.sub(r"\s+", " ", "".join(self.cell)).strip()
            self.row.append((text, self.colspan))
            self.cell = None
        elif tag == "tr" and self.row is not None:
            key = "head" if self.section == "thead" else "body"
            self.tables[self.current][key].append(self.row)
            self.row = None

    def handle_data(self, data):
        if self.cell is not None:
            self.cell.append(data)


def column_labels(head_rows):
    """Libelles de colonnes a partir de la 1re ligne d'entete (colspan deplie)."""
    labels = []
    for text, span in head_rows[0]:
        labels.extend([text.replace(" ", "")] * span)
    return labels


def to_number(text):
    t = text.replace(",", "").strip()
    try:
        return float(t)
    except ValueError:
        return None


def load_gtengine():
    """Retourne ({(groupe, nom): {bop: (ps, kg), 'bal': avant%}}, version du jeu)."""
    result = {}
    versions = set()
    wanted = [f"spec_table_{b}" for b in BOP_TYPES]
    for g in GROUPS:
        page = fetch(GTENGINE_PAGE.format(g=g))
        versions.update(re.findall(r"Ver\.\s*(1\.\d+)", page))
        parser = TableParser(wanted)
        parser.feed(page)
        for bop in BOP_TYPES:
            table = parser.tables.get(f"spec_table_{bop}")
            if not table or not table["head"]:
                raise RuntimeError(f"GT Engine Gr.{g} : tableau BoP '{bop}' introuvable")
            labels = column_labels(table["head"])
            try:
                c_car = len(labels) - 1 - labels[::-1].index("Car")   # nom complet (2e colonne Car)
                c_pwr = [i for i, l in enumerate(labels) if re.match(r"Max\.P(ower|wr\.)\[PS\]", l)]
                c_kg = labels.index("Wt.[kg]")
                c_bal = labels.index("Fr/RrWt.Bal.")
            except ValueError as exc:
                raise RuntimeError(f"GT Engine Gr.{g} : colonne absente ({exc})")
            for row in table["body"]:
                cells = [text for text, _ in row]
                if len(cells) < len(labels) or cells[c_car] in ("", "-", "(Average)"):
                    continue
                # Gr.1 hybride : 2 colonnes de puissance, on garde la plus grande
                pwr = [to_number(cells[i]) for i in c_pwr]
                pwr = max([p for p in pwr if p is not None], default=0)
                kg = to_number(cells[c_kg]) or 0
                entry = result.setdefault((g, cells[c_car]), {})
                entry[bop] = (int(round(pwr)), int(round(kg)))
                bal = re.match(r"(\d+)\s*:\s*\d+", cells[c_bal])
                if bal:
                    entry["bal"] = int(bal.group(1))
        time.sleep(2)  # politesse envers le site
    version = max(versions, key=lambda v: [int(x) for x in v.split(".")]) if versions else "?"
    return result, version


# ---------------------------------------------------------------------------
# Rapprochement et ecriture
# ---------------------------------------------------------------------------
def match(official, gte):
    by_key = {(c["grp"], norm(c["name"])): c for c in official.values()}
    matched, unmatched = {}, []
    for (g, name), data in gte.items():
        if name in NAME_OVERRIDES:
            car_id = NAME_OVERRIDES[name]
            if car_id is None:
                continue
            car = official.get(car_id)
        else:
            car = by_key.get((g, norm(name)))
            if not car:
                n = norm(name)
                cands = [c for c in official.values() if c["grp"] == g and
                         (norm(c["name"]).endswith(n) or norm(c["name"]).startswith(n))]
                car = cands[0] if len(cands) == 1 else None
        if car:
            matched[car["id"]] = data
        else:
            unmatched.append(f"Gr.{g} {name}")
    return matched, unmatched


def write_files(out_dir, official, matched, version):
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    for old in out.glob("*.txt"):
        old.unlink()
    index = [f"# Fiches voitures GT7 Gr.1-4 - BoP version {version}",
             "# code | groupe | transmission | BoP GT Engine | nom"]
    # Catalogue lu par le HUD : code|groupe|transmission|rpm puissance|rpm couple|
    # % poids AV|BoP H PS|kg|BoP M PS|kg|BoP B PS|kg|nom (nom en dernier)
    catalog = [f"ver={version}", f"count={len(official)}"]
    for car_id in sorted(official, key=int):
        c = official[car_id]
        d = matched.get(car_id, {})
        lines = [
            f"id={car_id}",
            f"name={c['name']}",
            f"ver={version}",
            f"grp={c['grp']}",
            f"dt={c['dt']}",
            f"rpm_pwr={c['rpm_pwr']}",
            f"rpm_trq={c['rpm_trq']}",
            f"bal_f={d.get('bal', 0)}",
        ]
        for bop in BOP_TYPES:
            ps, kg = d.get(bop, (0, 0))
            lines.append(f"{bop}={ps},{kg}")   # puissance PS, poids kg
        (out / f"{car_id}.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
        index.append(f"{car_id} | Gr.{c['grp']} | {c['dt']} | {'oui' if d else 'NON'} | {c['name']}")
        bop = [str(x) for b in BOP_TYPES for x in d.get(b, (0, 0))]
        name = c["name"].replace("|", "/")
        catalog.append("|".join([car_id, c["grp"], c["dt"], str(c["rpm_pwr"]), str(c["rpm_trq"]),
                                 str(d.get("bal", 0))] + bop + [name]))
    (out / "index.txt").write_text("\n".join(index) + "\n", encoding="utf-8")
    (out / "all.txt").write_text("\n".join(catalog) + "\n", encoding="utf-8")


def main():
    out_dir = sys.argv[1] if len(sys.argv) > 1 else "cars"
    official = load_official()
    print(f"Site officiel : {len(official)} voitures Gr.1-4")
    gte, version = load_gtengine()
    print(f"GT Engine : {len(gte)} voitures, BoP version {version}")
    matched, unmatched = match(official, gte)
    print(f"Rapprochees : {len(matched)} / {len(official)}")
    for name in unmatched:
        print(f"  non rapprochee : {name}")
    if len(matched) < MIN_MATCH_RATIO * len(official):
        raise RuntimeError("trop peu de voitures rapprochees : un site a sans doute change, rien n'est ecrit")
    write_files(out_dir, official, matched, version)
    print(f"Fiches ecrites dans {out_dir}/")


if __name__ == "__main__":
    try:
        main()
    except RuntimeError as exc:
        print(f"ERREUR : {exc}")
        sys.exit(1)