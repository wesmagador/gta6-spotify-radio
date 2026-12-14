#!/usr/bin/env python3
"""
Gera o overlay XML da tela nativa do celular (homescreen + app Vice Music)
usando <RawText> diretamente nos elementos UIText do RBF0 (sem alterar .zldbmt),
validando e empacotando em mods/rpf/data.rpf sem tocar nos arquivos originais do jogo.
"""

import json
import re
import subprocess
import sys
import urllib.request
import xml.etree.ElementTree as ET
from pathlib import Path

PHONE_MOD_DIR = Path(__file__).resolve().parent
SRC_HOMESCREEN = (
    PHONE_MOD_DIR
    / "src_xml"
    / "data.rpf"
    / "data"
    / "ui"
    / "ui_content.rpf"
    / "phone"
    / "app_homescreen"
    / "screens"
    / "homescreen_main.zmt.xml"
)
MOD_FILES_DIR = PHONE_MOD_DIR / "mod_files"
DST_HOMESCREEN = (
    MOD_FILES_DIR
    / "data.rpf"
    / "data"
    / "ui"
    / "ui_content.rpf"
    / "phone"
    / "app_homescreen"
    / "screens"
    / "homescreen_main.zmt.xml"
)

GAME_DIR = Path(r"D:\Jogos Portados\GTA 6")
LARP_MODS_DIR = Path(r"C:\Users\Wesley\AppData\Local\larp\mods")
MUSICS_DIR = LARP_MODS_DIR / "musics"
INI_PATH = LARP_MODS_DIR / "ViceRadio.ini"
OUT_RPF_DIR = LARP_MODS_DIR / "rpf"

VICERPF_EXE = Path(
    r"C:\Users\Wesley\.gemini\antigravity\scratch\vicerpf-tools\vicerpf-v0.3.3-windows-x64\vicerpf.exe"
)
NAMES_TXT = Path(
    r"C:\Users\Wesley\.gemini\antigravity\scratch\vicerpf-tools\names.txt"
)


def scan_mp3_titles(max_slots: int = 20) -> list[str]:
    files = []
    if MUSICS_DIR.is_dir():
        files = [
            p
            for p in MUSICS_DIR.iterdir()
            if p.is_file() and p.name.lower().endswith(".mp3") and len(p.name) > 4
        ]
        files.sort(key=lambda p: p.name.lower())
    out: list[str] = []
    for i in range(max_slots):
        if i < len(files):
            stem = files[i].stem.strip()[:42]
            out.append(f"{i + 1:02d}. {stem}")
        else:
            out.append(f"Faixa MP3 #{i + 1:02d}")
    return out


def read_spotify_playlist_url() -> str:
    default_url = "https://open.spotify.com/playlist/37i9dQZF1DXcBWIGoYBM5M"
    if not INI_PATH.is_file():
        return default_url
    try:
        txt = INI_PATH.read_text(encoding="utf-8", errors="ignore")
        m = re.search(r"^\s*spotify_playlist\s*=\s*(.+)$", txt, re.MULTILINE)
        if m:
            val = m.group(1).strip()
            if val:
                return val
    except Exception:
        pass
    return default_url


def fetch_spotify_titles(max_slots: int = 20) -> tuple[list[str], int]:
    url = read_spotify_playlist_url()
    m = re.search(r"playlist[/:]([A-Za-z0-9]+)", url)
    pid = m.group(1) if m else "37i9dQZF1DXcBWIGoYBM5M"
    embed_url = f"https://open.spotify.com/embed/playlist/{pid}"

    parsed_titles: list[str] = []
    try:
        req = urllib.request.Request(
            embed_url,
            headers={"User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64)"},
        )
        with urllib.request.urlopen(req, timeout=5) as resp:
            html = resp.read().decode("utf-8", errors="ignore")
        nm = re.search(
            r'<script[^>]*id="__NEXT_DATA__"[^>]*>(.*?)</script>', html, re.DOTALL
        )
        if nm:
            data = json.loads(nm.group(1))
            tlist = (
                data.get("props", {})
                .get("pageProps", {})
                .get("state", {})
                .get("data", {})
                .get("entity", {})
                .get("trackList", [])
            )
            for item in tlist[:max_slots]:
                title = str(item.get("title", "")).strip()
                sub = str(item.get("subtitle", "")).strip()
                if title and sub:
                    label = f"{title} - {sub}"
                elif title:
                    label = title
                else:
                    continue
                parsed_titles.append(label[:42])
    except Exception as ex:
        print(f"[build_phone_ui] Aviso Spotify prefetch: {ex}")

    out: list[str] = []
    for i in range(max_slots):
        if i < len(parsed_titles):
            out.append(f"{i + 1:02d}. {parsed_titles[i]}")
        else:
            out.append(f"Spotify • Faixa #{i + 1:02d}")
    return out, len(parsed_titles)


def make_el(tag: str, attrib: dict | None = None, text: str | None = None) -> ET.Element:
    el = ET.Element(tag, attrib or {})
    if text is not None:
        el.text = text
    return el


def add_link_request(
    parent: ET.Element,
    local_member: str,
    abs_path: str,
    converter_xml: ET.Element | None = None,
) -> ET.Element:
    item = ET.SubElement(parent, "Item")
    mp = ET.SubElement(item, "MemberPath")
    ET.SubElement(mp, "PathType").text = "PATH_LOCAL"
    ET.SubElement(mp, "Path").text = local_member
    bs = ET.SubElement(item, "BindingSetup")
    ET.SubElement(bs, "PathType").text = "PATH_ABSOLUTE"
    ET.SubElement(bs, "Path").text = abs_path
    if converter_xml is not None:
        item.append(converter_xml)
    return item


def add_local_link_request(
    parent: ET.Element, local_member: str, local_source: str
) -> ET.Element:
    item = ET.SubElement(parent, "Item")
    mp = ET.SubElement(item, "MemberPath")
    ET.SubElement(mp, "PathType").text = "PATH_LOCAL"
    ET.SubElement(mp, "Path").text = local_member
    bs = ET.SubElement(item, "BindingSetup")
    ET.SubElement(bs, "PathType").text = "PATH_LOCAL"
    ET.SubElement(bs, "Path").text = local_source
    return item


def make_bool_cmp_int_converter(value: int, operator: str | None = None) -> ET.Element:
    conv = make_el("Converter", {"type": "rage__fwuiBoolValueConversion"})
    tv = ET.SubElement(conv, "TargetValue", {"type": "rage__fwuiValueInt"})
    if value != 0:
        ET.SubElement(tv, "value", {"value": f"int:{value}"})
    if operator is not None:
        ET.SubElement(conv, "Operator").text = operator
    return conv


def make_int_dict_converter(mapping: dict[int, str], default: str | None = None) -> ET.Element:
    conv = make_el("Converter", {"type": "rage__fwuiIntHashStringDictionaryConversion"})
    if default is not None:
        ET.SubElement(conv, "ApplyDefault", {"value": "bool:true"})
        ET.SubElement(conv, "Default").text = default
    d = ET.SubElement(conv, "Dictionary")
    for k, v in mapping.items():
        ET.SubElement(d, "Item", {"key": str(k)}).text = v
    return conv


def make_raw_text(
    name: str,
    style: str,
    color: str,
    raw_text: str,
    vis_binding: str | None = None,
    vis_eq: int | None = None,
    vis_neq: int | None = None,
    vis_gt: int | None = None,
) -> ET.Element:
    el = make_el("Item", {"type": "UIText"})
    lp = ET.SubElement(el, "LayoutParams")
    ET.SubElement(lp, "maxWidth", {"value": "float:680.0"})
    ET.SubElement(lp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(lp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(lp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(lp, "verticalAlignment").text = "VALIGN_TOP"

    if vis_binding is not None:
        links = ET.SubElement(ET.SubElement(el, "BindingSet"), "LinkRequests")
        if vis_eq is not None:
            add_link_request(links, "Visible", vis_binding, make_bool_cmp_int_converter(vis_eq))
        elif vis_neq is not None:
            add_link_request(
                links, "Visible", vis_binding, make_bool_cmp_int_converter(vis_neq, "NOT_EQUAL")
            )
        elif vis_gt is not None:
            add_link_request(
                links, "Visible", vis_binding, make_bool_cmp_int_converter(vis_gt, "GREATER")
            )

    ET.SubElement(el, "Style").text = style
    ET.SubElement(el, "Name").text = name
    ET.SubElement(el, "Color").text = color
    ET.SubElement(el, "RawText").text = raw_text
    ET.SubElement(el, "ParagraphStyle").text = "SINGLELINE"
    ET.SubElement(el, "TruncationType").text = "ELLIPSIS"
    if vis_binding is not None and ((vis_eq is not None and vis_eq != 0) or vis_gt is not None):
        ET.SubElement(el, "Visible", {"value": "bool:false"})
    return el


def make_stacked_panel(name: str, children: list[ET.Element]) -> ET.Element:
    pan = make_el("Item", {"type": "rage__fwuiPanel"})
    lp = ET.SubElement(pan, "LayoutParams")
    ET.SubElement(lp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(lp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(lp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(lp, "verticalAlignment").text = "VALIGN_TOP"
    ET.SubElement(pan, "Name").text = name
    ch = ET.SubElement(pan, "Children")
    for c in children:
        ch.append(c)
    return pan


def make_section_header(name: str, raw_text: str) -> ET.Element:
    el = make_raw_text(name, "WIDGET_SUBHEADER_TEXT", "COLOR_VALUE_FITNESS_STRENGTH", raw_text)
    lp = el.find("LayoutParams")
    ET.SubElement(lp, "topMargin", {"value": "float:12.0"})
    ET.SubElement(lp, "leftMargin", {"value": "float:8.0"})
    return el


def wrap_focusable_card(
    name: str,
    action_hash: str,
    inner_children: list[ET.Element],
    vis_binding: str | None = None,
    vis_eq: int | None = None,
    vis_gt: int | None = None,
) -> ET.Element:
    card = make_el("Item", {"type": "rage__fwuiPanel"})
    lp = ET.SubElement(card, "LayoutParams")
    ET.SubElement(lp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(lp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(lp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(lp, "verticalAlignment").text = "VALIGN_TOP"

    bs = ET.SubElement(card, "BehaviorSet")
    behs = ET.SubElement(bs, "Behaviors")

    b_focus = ET.SubElement(behs, "Item", {"type": "uiScreenFocusableBehavior"})
    ET.SubElement(b_focus, "Name").text = "focusable"
    ET.SubElement(b_focus, "Enabled", {"value": "bool:false"})

    b_fe = ET.SubElement(behs, "Item", {"type": "uiFocusedScriptEventBehavior"})
    ET.SubElement(b_fe, "Name").text = "focus"
    ET.SubElement(b_fe, "Enabled", {"value": "bool:false"})
    ET.SubElement(b_fe, "EventChannel").text = "CELLPHONE"

    b_sel = ET.SubElement(behs, "Item", {"type": "uiScreenSelectableBehavior"})
    ET.SubElement(b_sel, "Name").text = "selectable"
    ET.SubElement(b_sel, "Enabled", {"value": "bool:false"})
    ET.SubElement(b_sel, "Flags").text = "OP_TRIGGER_FLAGS_ON_SELECT"
    op = ET.SubElement(b_sel, "ScriptEventOp")
    ET.SubElement(op, "EventChannel").text = "ARCADE_GAME"
    ET.SubElement(op, "HashParameter").text = action_hash
    ET.SubElement(b_sel, "HintText").text = "IB_SELECT"
    ET.SubElement(b_sel, "Message").text = "rage__fwuiInputMessageAccept"

    b_disp = ET.SubElement(behs, "Item", {"type": "rage__fwuiDisplayObjectBehavior"})
    ET.SubElement(b_disp, "SymbolName").text = "flash.display.Sprite"

    links = ET.SubElement(ET.SubElement(card, "BindingSet"), "LinkRequests")
    add_link_request(
        links,
        "BehaviorSet.Behaviors.focusable.Enabled",
        "ViceMusic._screenMode",
        make_bool_cmp_int_converter(1),
    )
    add_link_request(
        links,
        "BehaviorSet.Behaviors.focus.Enabled",
        "ViceMusic._screenMode",
        make_bool_cmp_int_converter(1),
    )
    add_link_request(
        links,
        "BehaviorSet.Behaviors.selectable.Enabled",
        "ViceMusic._screenMode",
        make_bool_cmp_int_converter(1),
    )
    if vis_binding is not None:
        if vis_gt is not None:
            add_link_request(
                links, "Visible", vis_binding, make_bool_cmp_int_converter(vis_gt, "GREATER")
            )
            add_link_request(
                links, "Enabled", vis_binding, make_bool_cmp_int_converter(vis_gt, "GREATER")
            )
        elif vis_eq is not None:
            add_link_request(links, "Visible", vis_binding, make_bool_cmp_int_converter(vis_eq))
            add_link_request(links, "Enabled", vis_binding, make_bool_cmp_int_converter(vis_eq))

    ET.SubElement(card, "Name").text = name
    if vis_binding is not None:
        ET.SubElement(card, "Visible", {"value": "bool:false"})
        ET.SubElement(card, "Enabled", {"value": "bool:false"})

    children = ET.SubElement(card, "Children")

    # Borda de foco no estilo Fitness (arredondada)
    adorn = make_el("Item", {"type": "UIRectangle"})
    alp = ET.SubElement(adorn, "LayoutParams")
    ET.SubElement(alp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(alp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(alp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(alp, "verticalAlignment").text = "VALIGN_STRETCH"
    alinks = ET.SubElement(ET.SubElement(adorn, "BindingSet"), "LinkRequests")
    add_local_link_request(
        alinks, "Visible", "^.^.BehaviorSet.Behaviors.focusable.Focused"
    )
    ET.SubElement(adorn, "Name").text = f"{name}_FocusAdorn"
    ET.SubElement(adorn, "Color").text = "COLOR_STATE_FOCUS_FITNESS_APP"
    rp = ET.SubElement(adorn, "RadiusProperties")
    ET.SubElement(rp, "RadiusX", {"value": "float:16.0"})
    ET.SubElement(rp, "RadiusY", {"value": "float:16.0"})
    children.append(adorn)

    # Fundo escuro interno arredondado
    inner = make_el("Item", {"type": "rage__fwuiPanel"})
    ilp = ET.SubElement(inner, "LayoutParams")
    for m in ("leftMargin", "topMargin", "rightMargin", "bottomMargin"):
        ET.SubElement(ilp, m, {"value": "float:6.0"})
    ET.SubElement(ilp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(ilp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(ilp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(ilp, "verticalAlignment").text = "VALIGN_TOP"
    ET.SubElement(inner, "Name").text = f"{name}_Container"
    ic = ET.SubElement(inner, "Children")

    bg = make_el("Item", {"type": "UIRectangle"})
    blp = ET.SubElement(bg, "LayoutParams")
    ET.SubElement(blp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(blp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(blp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(blp, "verticalAlignment").text = "VALIGN_STRETCH"
    ET.SubElement(bg, "Name").text = f"{name}_BG"
    ET.SubElement(bg, "Color").text = "COLOR_APP_FITNESS_PRIMARY_BACKGROUND"
    brp = ET.SubElement(bg, "RadiusProperties")
    ET.SubElement(brp, "RadiusX", {"value": "float:14.0"})
    ET.SubElement(brp, "RadiusY", {"value": "float:14.0"})
    ic.append(bg)

    stack = make_el("Item", {"type": "rage__fwuiStackPanel"})
    slp = ET.SubElement(stack, "LayoutParams")
    ET.SubElement(slp, "leftMargin", {"value": "float:24.0"})
    ET.SubElement(slp, "topMargin", {"value": "float:20.0"})
    ET.SubElement(slp, "rightMargin", {"value": "float:24.0"})
    ET.SubElement(slp, "bottomMargin", {"value": "float:20.0"})
    ET.SubElement(slp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(slp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(slp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(slp, "verticalAlignment").text = "VALIGN_TOP"
    ssp = ET.SubElement(stack, "SpecializedLayoutParams", {"type": "rage__StackPanelParams"})
    ET.SubElement(ssp, "padding", {"value": "float:10.0"})
    ET.SubElement(stack, "Name").text = f"{name}_Stack"
    sc = ET.SubElement(stack, "Children")
    for ch in inner_children:
        sc.append(ch)
    ic.append(stack)

    children.append(inner)
    return card


def build_homescreen_tile_container() -> ET.Element:
    container = make_el("Item", {"type": "rage__fwuiPanel"})
    lp = ET.SubElement(container, "LayoutParams")
    # Hitbox de navegacao estritamente abaixo do WPAN_AppList (row=5: y=676..736, acima de GRD_AppName)
    ET.SubElement(lp, "leftMargin", {"value": "float:416.0"})
    ET.SubElement(lp, "topMargin", {"value": "float:4.0"})
    ET.SubElement(lp, "width", {"value": "float:144.0"})
    ET.SubElement(lp, "height", {"value": "float:60.0"})
    ET.SubElement(lp, "widthContentMode").text = "CONTENT_MODE_RAW"
    ET.SubElement(lp, "heightContentMode").text = "CONTENT_MODE_RAW"
    ET.SubElement(lp, "horizontalAlignment").text = "HALIGN_LEFT"
    ET.SubElement(lp, "verticalAlignment").text = "VALIGN_TOP"

    bs = ET.SubElement(container, "BehaviorSet")
    behs = ET.SubElement(bs, "Behaviors")
    nav = ET.SubElement(behs, "Item", {"type": "uiScreenNavigationBehavior"})
    ET.SubElement(nav, "Name").text = "navigable"

    dlp = ET.SubElement(container, "DependencyLayoutParams", {"type": "rage__GridChildParams"})
    ET.SubElement(dlp, "row", {"value": "int:5"})
    ET.SubElement(dlp, "column", {"value": "int:1"})
    ET.SubElement(container, "Name").text = "PAN_ViceMusic_Container"

    cc = ET.SubElement(container, "Children")
    tile = make_el("Item", {"type": "rage__fwuiPanel"})
    tlp = ET.SubElement(tile, "LayoutParams")
    ET.SubElement(tlp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(tlp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(tlp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(tlp, "verticalAlignment").text = "VALIGN_STRETCH"

    tbs = ET.SubElement(tile, "BehaviorSet")
    tbehs = ET.SubElement(tbs, "Behaviors")

    bf = ET.SubElement(tbehs, "Item", {"type": "uiScreenFocusableBehavior"})
    ET.SubElement(bf, "Name").text = "focusable"

    bfe1 = ET.SubElement(tbehs, "Item", {"type": "uiFocusedScriptEventBehavior"})
    ET.SubElement(bfe1, "Name").text = "focus"
    ET.SubElement(bfe1, "EventChannel").text = "CELLPHONE"

    bfe2 = ET.SubElement(tbehs, "Item", {"type": "uiFocusedScriptEventBehavior"})
    ET.SubElement(bfe2, "Name").text = "focusMod"
    ET.SubElement(bfe2, "EventChannel").text = "ARCADE_GAME"
    ET.SubElement(bfe2, "HashParameter").text = "VICE_MUSIC_FOCUS"
    ET.SubElement(bfe2, "NotifyFocusOnBindingMemberUpdate", {"value": "bool:true"})

    bsel = ET.SubElement(tbehs, "Item", {"type": "uiScreenSelectableBehavior"})
    ET.SubElement(bsel, "Name").text = "selectable"
    ET.SubElement(bsel, "Flags").text = "OP_TRIGGER_FLAGS_ON_SELECT"
    op = ET.SubElement(bsel, "ScriptEventOp")
    ET.SubElement(op, "EventChannel").text = "ARCADE_GAME"
    ET.SubElement(op, "HashParameter").text = "VICE_MUSIC_OPEN"
    ET.SubElement(bsel, "HintText").text = "IB_SELECT"
    ET.SubElement(bsel, "Message").text = "rage__fwuiInputMessageAccept"

    bdisp = ET.SubElement(tbehs, "Item", {"type": "rage__fwuiDisplayObjectBehavior"})
    ET.SubElement(bdisp, "SymbolName").text = "flash.display.Sprite"

    ET.SubElement(tile, "Name").text = "PAN_ViceMusicApp"
    tc = ET.SubElement(tile, "Children")

    # Camada visual separada (posiciona o icone rosa em Row 4 Col 3: 416, 528 sem sobrepor a hitbox!)
    vis = make_el("Item", {"type": "rage__fwuiPanel"})
    vlp = ET.SubElement(vis, "LayoutParams")
    ET.SubElement(vlp, "topMargin", {"value": "float:-148.0"})
    ET.SubElement(vlp, "width", {"value": "float:144.0"})
    ET.SubElement(vlp, "height", {"value": "float:144.0"})
    ET.SubElement(vlp, "widthContentMode").text = "CONTENT_MODE_RAW"
    ET.SubElement(vlp, "heightContentMode").text = "CONTENT_MODE_RAW"
    ET.SubElement(vlp, "horizontalAlignment").text = "HALIGN_LEFT"
    ET.SubElement(vlp, "verticalAlignment").text = "VALIGN_TOP"
    ET.SubElement(vis, "Name").text = "PAN_ViceMusicVisual"
    vc = ET.SubElement(vis, "Children")

    hl = make_el("Item", {"type": "UICircle"})
    hllp = ET.SubElement(hl, "LayoutParams")
    ET.SubElement(hllp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(hllp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(hllp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(hllp, "verticalAlignment").text = "VALIGN_STRETCH"
    hlinks = ET.SubElement(ET.SubElement(hl, "BindingSet"), "LinkRequests")
    add_local_link_request(
        hlinks, "Visible", "^.^.^.BehaviorSet.Behaviors.focusable.Focused"
    )
    ET.SubElement(hl, "Style").text = "APP_TILE_FOCUSED"
    ET.SubElement(hl, "Name").text = "CIRC_ViceMusic_Highlight"
    vc.append(hl)

    ip = make_el("Item", {"type": "rage__fwuiPanel"})
    iplp = ET.SubElement(ip, "LayoutParams")
    ET.SubElement(iplp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(iplp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(iplp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(iplp, "verticalAlignment").text = "VALIGN_STRETCH"
    ET.SubElement(ip, "Name").text = "PAN_ViceMusicIcon"
    ipc = ET.SubElement(ip, "Children")

    ds = make_el("Item", {"type": "UIImage"})
    dslp = ET.SubElement(ds, "LayoutParams")
    ET.SubElement(dslp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(dslp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(dslp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(dslp, "verticalAlignment").text = "VALIGN_STRETCH"
    ET.SubElement(ds, "SpecializedLayoutParams", {"type": "rage__fwuiStretchParams"})
    ET.SubElement(ds, "Name").text = "IMG_ViceMusic_DropShadow"
    ET.SubElement(ds, "TiledTextureId").text = "APP_ICON_BACKGROUND_BLUR"
    ipc.append(ds)

    cbg = make_el("Item", {"type": "UICircle"})
    cbglp = ET.SubElement(cbg, "LayoutParams")
    for m in ("leftMargin", "topMargin", "rightMargin", "bottomMargin"):
        ET.SubElement(cbglp, m, {"value": "float:8.0"})
    ET.SubElement(cbglp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(cbglp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(cbglp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(cbglp, "verticalAlignment").text = "VALIGN_STRETCH"
    ET.SubElement(cbg, "Color").text = "COLOR_PINK"
    ET.SubElement(cbg, "Name").text = "CIRC_ViceMusic_BG"
    ipc.append(cbg)

    ico = make_el("Item", {"type": "UIImage"})
    icolp = ET.SubElement(ico, "LayoutParams")
    for m in ("leftMargin", "topMargin", "rightMargin", "bottomMargin"):
        ET.SubElement(icolp, m, {"value": "float:32.0"})
    ET.SubElement(icolp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(icolp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(icolp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(icolp, "verticalAlignment").text = "VALIGN_STRETCH"
    ET.SubElement(ico, "SpecializedLayoutParams", {"type": "rage__fwuiStretchParams"})
    ET.SubElement(ico, "Name").text = "IMG_ViceMusic_Icon"
    ET.SubElement(ico, "TiledTextureId").text = "NOTIFICATION_HEADPHONES"
    ipc.append(ico)

    vc.append(ip)
    tc.append(vis)
    cc.append(tile)
    return container


def build_track_list_stack(
    name: str,
    tab_val: int,
    titles: list[str],
    count_binding: str,
    playing_binding: str,
    card_prefix: str,
    act_prefix: str,
) -> ET.Element:
    stack = make_el("Item", {"type": "rage__fwuiStackPanel"})
    slp = ET.SubElement(stack, "LayoutParams")
    ET.SubElement(slp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(slp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(slp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(slp, "verticalAlignment").text = "VALIGN_TOP"

    sbs = ET.SubElement(stack, "BehaviorSet")
    sbehs = ET.SubElement(sbs, "Behaviors")
    bdisp = ET.SubElement(sbehs, "Item", {"type": "rage__fwuiDisplayObjectBehavior"})
    ET.SubElement(bdisp, "SymbolName").text = "flash.display.Sprite"

    links = ET.SubElement(ET.SubElement(stack, "BindingSet"), "LinkRequests")
    add_link_request(links, "Visible", "ViceMusic._tab", make_bool_cmp_int_converter(tab_val))
    add_link_request(links, "Enabled", "ViceMusic._tab", make_bool_cmp_int_converter(tab_val))

    ssp = ET.SubElement(stack, "SpecializedLayoutParams", {"type": "rage__StackPanelParams"})
    ET.SubElement(ssp, "padding", {"value": "float:16.0"})
    ET.SubElement(stack, "Name").text = name
    if tab_val != 0:
        ET.SubElement(stack, "Visible", {"value": "bool:false"})
        ET.SubElement(stack, "Enabled", {"value": "bool:false"})

    children = ET.SubElement(stack, "Children")
    for i in range(len(titles)):
        sub_pan = make_stacked_panel(
            f"PAN_{card_prefix}_Sub_{i}",
            [
                make_raw_text(
                    f"TXT_{card_prefix}_PlayNow_{i}",
                    "WIDGET_SUBHEADER_TEXT",
                    "COLOR_APP_FITNESS_GREEN",
                    "Tocando agora",
                    vis_binding=playing_binding,
                    vis_eq=i,
                ),
                make_raw_text(
                    f"TXT_{card_prefix}_Tap_{i}",
                    "WIDGET_SUBHEADER_TEXT",
                    "COLOR_WHITE",
                    "Aperte para tocar",
                    vis_binding=playing_binding,
                    vis_neq=i,
                ),
            ],
        )
        children.append(
            wrap_focusable_card(
                f"{card_prefix}_{i}",
                f"{act_prefix}_{i}",
                [
                    make_raw_text(
                        f"TXT_{card_prefix}_Title_{i}",
                        "WIDGET_HEADER_TEXT",
                        "COLOR_WHITE",
                        titles[i],
                    ),
                    sub_pan,
                ],
                vis_binding=count_binding,
                vis_gt=i,
            )
        )
    return stack


def build_vice_music_screen(mp3_titles: list[str], sp_titles: list[str]) -> ET.Element:
    screen = make_el("Item", {"type": "rage__fwuiGrid"})
    lp = ET.SubElement(screen, "LayoutParams")
    ET.SubElement(lp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(lp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(lp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(lp, "verticalAlignment").text = "VALIGN_STRETCH"

    links = ET.SubElement(ET.SubElement(screen, "BindingSet"), "LinkRequests")
    add_link_request(links, "Visible", "ViceMusic._screenMode", make_bool_cmp_int_converter(1))
    add_link_request(links, "Enabled", "ViceMusic._screenMode", make_bool_cmp_int_converter(1))

    slp = ET.SubElement(screen, "SpecializedLayoutParams", {"type": "rage__GridParams"})
    cols = ET.SubElement(slp, "columns")
    ET.SubElement(cols, "Item")
    rows = ET.SubElement(slp, "rows")
    r0 = ET.SubElement(rows, "Item")
    ET.SubElement(r0, "type").text = "SIZING_TYPE_AUTO"
    ET.SubElement(rows, "Item")

    ET.SubElement(screen, "Name").text = "PAN_ViceMusicScreen"
    ET.SubElement(screen, "Visible", {"value": "bool:false"})
    ET.SubElement(screen, "Enabled", {"value": "bool:false"})
    children = ET.SubElement(screen, "Children")

    # Fundo geral estilo Fitness
    bg = make_el("Item", {"type": "UIRectangle"})
    bglp = ET.SubElement(bg, "LayoutParams")
    ET.SubElement(bglp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(bglp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(bglp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(bglp, "verticalAlignment").text = "VALIGN_STRETCH"
    bdlp = ET.SubElement(bg, "DependencyLayoutParams", {"type": "rage__GridChildParams"})
    ET.SubElement(bdlp, "rowSpan", {"value": "int:2"})
    ET.SubElement(bdlp, "ChildSpanFlags").text = "ROWS_TYPE_DIFFER"
    ET.SubElement(bg, "Name").text = "RECT_VM_Background"
    ET.SubElement(bg, "Color").text = "COLOR_APP_FITNESS_SECONDARY_BACKGROUND"
    children.append(bg)

    # Top Header (row=0)
    hdr = make_el("Item", {"type": "rage__fwuiGrid"})
    hlp = ET.SubElement(hdr, "LayoutParams")
    ET.SubElement(hlp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(hlp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(hlp, "horizontalAlignment").text = "HALIGN_STRETCH"
    hslp = ET.SubElement(hdr, "SpecializedLayoutParams", {"type": "rage__GridParams"})
    hcols = ET.SubElement(hslp, "columns")
    ET.SubElement(hcols, "Item")
    hc1 = ET.SubElement(hcols, "Item")
    ET.SubElement(hc1, "type").text = "SIZING_TYPE_AUTO"
    hrows = ET.SubElement(hslp, "rows")
    hr0 = ET.SubElement(hrows, "Item")
    ET.SubElement(hr0, "type").text = "SIZING_TYPE_AUTO"
    hdlp = ET.SubElement(hdr, "DependencyLayoutParams", {"type": "rage__GridChildParams"})
    ET.SubElement(hdlp, "row", {"value": "int:0"})
    ET.SubElement(hdr, "Name").text = "GRD_VM_Header"
    hc = ET.SubElement(hdr, "Children")

    hbg = make_el("Item", {"type": "UIRectangle"})
    hbglp = ET.SubElement(hbg, "LayoutParams")
    ET.SubElement(hbglp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(hbglp, "verticalAlignment").text = "VALIGN_STRETCH"
    hbdlp = ET.SubElement(hbg, "DependencyLayoutParams", {"type": "rage__GridChildParams"})
    ET.SubElement(hbdlp, "columnSpan", {"value": "int:2"})
    ET.SubElement(hbdlp, "ChildSpanFlags").text = "COLUMNS_TYPE_DIFFER"
    ET.SubElement(hbg, "Name").text = "RECT_VM_HeaderBG"
    ET.SubElement(hbg, "Color").text = "COLOR_APP_FITNESS_PRIMARY_BACKGROUND"
    hc.append(hbg)

    hstack = make_el("Item", {"type": "rage__fwuiStackPanel"})
    hsl = ET.SubElement(hstack, "LayoutParams")
    ET.SubElement(hsl, "leftMargin", {"value": "float:40.0"})
    ET.SubElement(hsl, "topMargin", {"value": "float:36.0"})
    ET.SubElement(hsl, "bottomMargin", {"value": "float:28.0"})
    ET.SubElement(hsl, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(hsl, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(hsl, "horizontalAlignment").text = "HALIGN_STRETCH"
    hssp = ET.SubElement(hstack, "SpecializedLayoutParams", {"type": "rage__StackPanelParams"})
    ET.SubElement(hssp, "padding", {"value": "float:6.0"})
    hsdlp = ET.SubElement(hstack, "DependencyLayoutParams", {"type": "rage__GridChildParams"})
    ET.SubElement(hsdlp, "column", {"value": "int:0"})
    ET.SubElement(hstack, "Name").text = "STACK_VM_HeaderText"
    hsc = ET.SubElement(hstack, "Children")
    hsc.append(make_raw_text("TXT_VM_Title", "WIDGET_HEADER_TEXT", "COLOR_WHITE", "Vice Music"))
    hsc.append(
        make_stacked_panel(
            "PAN_VM_Status",
            [
                make_raw_text(
                    "TXT_VM_StStop",
                    "WIDGET_SUBHEADER_TEXT",
                    "COLOR_WHITE",
                    "Parado",
                    vis_binding="ViceMusic._playState",
                    vis_eq=0,
                ),
                make_raw_text(
                    "TXT_VM_StMp3",
                    "WIDGET_SUBHEADER_TEXT",
                    "COLOR_APP_FITNESS_GREEN",
                    "Tocando • MP3",
                    vis_binding="ViceMusic._playState",
                    vis_eq=1,
                ),
                make_raw_text(
                    "TXT_VM_StSp",
                    "WIDGET_SUBHEADER_TEXT",
                    "COLOR_APP_FITNESS_GREEN",
                    "Tocando • Spotify",
                    vis_binding="ViceMusic._playState",
                    vis_eq=2,
                ),
                make_raw_text(
                    "TXT_VM_StPause",
                    "WIDGET_SUBHEADER_TEXT",
                    "COLOR_APP_FITNESS_AMBER",
                    "Pausado",
                    vis_binding="ViceMusic._playState",
                    vis_eq=3,
                ),
            ],
        )
    )
    hc.append(hstack)

    av = make_el("Item", {"type": "rage__fwuiPanel"})
    avl = ET.SubElement(av, "LayoutParams")
    ET.SubElement(avl, "rightMargin", {"value": "float:40.0"})
    ET.SubElement(avl, "width", {"value": "float:96.0"})
    ET.SubElement(avl, "height", {"value": "float:96.0"})
    ET.SubElement(avl, "widthContentMode").text = "CONTENT_MODE_RAW"
    ET.SubElement(avl, "heightContentMode").text = "CONTENT_MODE_RAW"
    ET.SubElement(avl, "horizontalAlignment").text = "HALIGN_RIGHT"
    ET.SubElement(avl, "verticalAlignment").text = "VALIGN_CENTER"
    avdlp = ET.SubElement(av, "DependencyLayoutParams", {"type": "rage__GridChildParams"})
    ET.SubElement(avdlp, "column", {"value": "int:1"})
    ET.SubElement(av, "Name").text = "PAN_VM_Avatar"
    avc = ET.SubElement(av, "Children")
    avcirc = make_el("Item", {"type": "UICircle"})
    avclp = ET.SubElement(avcirc, "LayoutParams")
    ET.SubElement(avclp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(avclp, "verticalAlignment").text = "VALIGN_STRETCH"
    ET.SubElement(avcirc, "Name").text = "CIRC_VM_AvatarBG"
    ET.SubElement(avcirc, "Color").text = "COLOR_PINK"
    avc.append(avcirc)
    avimg = make_el("Item", {"type": "UIImage"})
    avilp = ET.SubElement(avimg, "LayoutParams")
    ET.SubElement(avilp, "width", {"value": "float:48.0"})
    ET.SubElement(avilp, "height", {"value": "float:48.0"})
    ET.SubElement(avilp, "widthContentMode").text = "CONTENT_MODE_RAW"
    ET.SubElement(avilp, "heightContentMode").text = "CONTENT_MODE_RAW"
    ET.SubElement(avilp, "horizontalAlignment").text = "HALIGN_CENTER"
    ET.SubElement(avilp, "verticalAlignment").text = "VALIGN_CENTER"
    ET.SubElement(avimg, "SpecializedLayoutParams", {"type": "rage__fwuiStretchParams"})
    ET.SubElement(avimg, "Name").text = "IMG_VM_AvatarIcon"
    ET.SubElement(avimg, "TiledTextureId").text = "NOTIFICATION_HEADPHONES"
    avc.append(avimg)
    hc.append(av)
    children.append(hdr)

    # ScrollViewer (row=1)
    sv = make_el("Item", {"type": "rage__fwuiScrollViewer"})
    svlp = ET.SubElement(sv, "LayoutParams")
    ET.SubElement(svlp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(svlp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(svlp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(svlp, "verticalAlignment").text = "VALIGN_STRETCH"

    svbs = ET.SubElement(sv, "BehaviorSet")
    svbehs = ET.SubElement(svbs, "Behaviors")
    svnav = ET.SubElement(svbehs, "Item", {"type": "uiScreenNavigationBehavior"})
    ET.SubElement(svnav, "Name").text = "navigable"
    ET.SubElement(svnav, "Enabled", {"value": "bool:false"})
    nd = ET.SubElement(svnav, "NavData")
    ET.SubElement(nd, "Flags").text = "NAV_FLAGS_WRAPPING_Y"
    svsf = ET.SubElement(svbehs, "Item", {"type": "uiSetFocusOnNavigableBehavior"})
    ET.SubElement(svsf, "Name").text = "setFocusMusic"
    ET.SubElement(svsf, "Enabled", {"value": "bool:false"})

    svlinks = ET.SubElement(ET.SubElement(sv, "BindingSet"), "LinkRequests")
    add_link_request(
        svlinks, "Visible", "ViceMusic._screenMode", make_bool_cmp_int_converter(1)
    )
    add_link_request(
        svlinks, "Enabled", "ViceMusic._screenMode", make_bool_cmp_int_converter(1)
    )
    add_link_request(
        svlinks,
        "BehaviorSet.Behaviors.navigable.Enabled",
        "ViceMusic._screenMode",
        make_bool_cmp_int_converter(1),
    )
    add_link_request(
        svlinks,
        "BehaviorSet.Behaviors.setFocusMusic.Enabled",
        "ViceMusic._screenMode",
        make_bool_cmp_int_converter(1),
    )
    add_link_request(
        svlinks,
        "BehaviorSet.Behaviors.setFocusMusic.FocusIndex",
        "ViceMusic._focusIdx",
    )

    svsp = ET.SubElement(sv, "SpecializedLayoutParams", {"type": "rage__ScrollViewerParams"})
    ET.SubElement(svsp, "vScrollBarVisibility").text = "SCROLLBAR_VISIBILITY_AUTO"
    ET.SubElement(svsp, "scrollHorizontally", {"value": "bool:false"})

    svdlp = ET.SubElement(sv, "DependencyLayoutParams", {"type": "rage__GridChildParams"})
    ET.SubElement(svdlp, "row", {"value": "int:1"})
    ET.SubElement(sv, "Name").text = "SV_ViceMusic"
    ET.SubElement(sv, "Visible", {"value": "bool:false"})
    ET.SubElement(sv, "Enabled", {"value": "bool:false"})

    svc = ET.SubElement(sv, "Children")
    body = make_el("Item", {"type": "rage__fwuiStackPanel"})
    bdlp2 = ET.SubElement(body, "LayoutParams")
    ET.SubElement(bdlp2, "leftMargin", {"value": "float:36.0"})
    ET.SubElement(bdlp2, "topMargin", {"value": "float:24.0"})
    ET.SubElement(bdlp2, "rightMargin", {"value": "float:36.0"})
    ET.SubElement(bdlp2, "bottomMargin", {"value": "float:48.0"})
    ET.SubElement(bdlp2, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(bdlp2, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(bdlp2, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(bdlp2, "verticalAlignment").text = "VALIGN_TOP"
    bdisp = ET.SubElement(
        ET.SubElement(ET.SubElement(body, "BehaviorSet"), "Behaviors"),
        "Item",
        {"type": "rage__fwuiDisplayObjectBehavior"},
    )
    ET.SubElement(bdisp, "SymbolName").text = "flash.display.Sprite"
    bsp = ET.SubElement(body, "SpecializedLayoutParams", {"type": "rage__StackPanelParams"})
    ET.SubElement(bsp, "padding", {"value": "float:16.0"})
    ET.SubElement(body, "Name").text = "STACK_VM_Body"
    bc = ET.SubElement(body, "Children")

    # 1. Fonte de Audio (MP3 Local / Spotify)
    bc.append(make_section_header("TXT_VM_SecSource", "Fonte de Áudio"))
    bc.append(
        wrap_focusable_card(
            "PRE_VM_SourceCard",
            "VM_ACT_TOGGLE_TAB",
            [
                make_stacked_panel(
                    "PAN_VM_SourceTitle",
                    [
                        make_raw_text(
                            "TXT_VM_TabMp3",
                            "WIDGET_HEADER_TEXT",
                            "COLOR_PINK",
                            "Vice Classics • MP3 Local",
                            vis_binding="ViceMusic._tab",
                            vis_eq=0,
                        ),
                        make_raw_text(
                            "TXT_VM_TabSp",
                            "WIDGET_HEADER_TEXT",
                            "COLOR_APP_FITNESS_GREEN",
                            "Vice Tops • Spotify",
                            vis_binding="ViceMusic._tab",
                            vis_eq=1,
                        ),
                    ],
                ),
                make_raw_text(
                    "TXT_VM_SourceHint",
                    "WIDGET_SUBHEADER_TEXT",
                    "COLOR_WHITE",
                    "Aperte para alternar MP3 / Spotify",
                ),
            ],
        )
    )

    # 2. Reprodutor + Medidor de Volume (estilo Fitness)
    bc.append(make_section_header("TXT_VM_SecPlayer", "Reprodutor"))

    vol_box = make_el("Item", {"type": "rage__fwuiPanel"})
    vblp = ET.SubElement(vol_box, "LayoutParams")
    ET.SubElement(vblp, "topMargin", {"value": "float:8.0"})
    ET.SubElement(vblp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(vblp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(vblp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(vblp, "verticalAlignment").text = "VALIGN_TOP"
    ET.SubElement(vol_box, "Name").text = "PAN_VM_VolumeCard"
    vbc = ET.SubElement(vol_box, "Children")

    vbbg = make_el("Item", {"type": "UIRectangle"})
    vbbglp = ET.SubElement(vbbg, "LayoutParams")
    ET.SubElement(vbbglp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(vbbglp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(vbbglp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(vbbglp, "verticalAlignment").text = "VALIGN_STRETCH"
    ET.SubElement(vbbg, "Name").text = "RECT_VM_VolBG"
    ET.SubElement(vbbg, "Color").text = "COLOR_PURE_BLACK"
    vbrp = ET.SubElement(vbbg, "RadiusProperties")
    ET.SubElement(vbrp, "RadiusX", {"value": "float:14.0"})
    ET.SubElement(vbrp, "RadiusY", {"value": "float:14.0"})
    vbc.append(vbbg)

    vbstack = make_el("Item", {"type": "rage__fwuiStackPanel"})
    vbslp = ET.SubElement(vbstack, "LayoutParams")
    for m in ("leftMargin", "topMargin", "rightMargin", "bottomMargin"):
        ET.SubElement(vbslp, m, {"value": "float:18.0"})
    ET.SubElement(vbslp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(vbslp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(vbslp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(vbslp, "verticalAlignment").text = "VALIGN_TOP"
    vbssp = ET.SubElement(vbstack, "SpecializedLayoutParams", {"type": "rage__StackPanelParams"})
    ET.SubElement(vbssp, "padding", {"value": "float:10.0"})
    ET.SubElement(vbstack, "Name").text = "STACK_VM_VolInner"
    vbsc = ET.SubElement(vbstack, "Children")

    vol_row = make_el("Item", {"type": "rage__fwuiGrid"})
    vrlp = ET.SubElement(vol_row, "LayoutParams")
    ET.SubElement(vrlp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(vrlp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(vrlp, "horizontalAlignment").text = "HALIGN_STRETCH"
    vrslp = ET.SubElement(vol_row, "SpecializedLayoutParams", {"type": "rage__GridParams"})
    vrcols = ET.SubElement(vrslp, "columns")
    ET.SubElement(vrcols, "Item")
    vrc1 = ET.SubElement(vrcols, "Item")
    ET.SubElement(vrc1, "type").text = "SIZING_TYPE_AUTO"
    vrrows = ET.SubElement(vrslp, "rows")
    vrr0 = ET.SubElement(vrrows, "Item")
    ET.SubElement(vrr0, "type").text = "SIZING_TYPE_AUTO"
    ET.SubElement(vol_row, "Name").text = "GRD_VM_VolHeader"
    vrc = ET.SubElement(vol_row, "Children")
    vrc.append(make_raw_text("TXT_VM_VolTitle", "WIDGET_SUBHEADER_TEXT", "COLOR_WHITE", "Volume"))

    vol_pct_pan = make_stacked_panel(
        "PAN_VM_VolPct",
        [
            make_raw_text(
                f"TXT_VM_Vol_{v}",
                "WIDGET_SUBHEADER_TEXT",
                "COLOR_WHITE",
                f"{v * 10}%",
                vis_binding="ViceMusic._volStep",
                vis_eq=v,
            )
            for v in range(11)
        ],
    )
    vpct_dlp = ET.SubElement(vol_pct_pan, "DependencyLayoutParams", {"type": "rage__GridChildParams"})
    ET.SubElement(vpct_dlp, "column", {"value": "int:1"})
    vrc.append(vol_pct_pan)
    vbsc.append(vol_row)

    meter_wrap = make_el("Item", {"type": "rage__fwuiPanel"})
    mwlp = ET.SubElement(meter_wrap, "LayoutParams")
    ET.SubElement(mwlp, "height", {"value": "float:24.0"})
    ET.SubElement(mwlp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(mwlp, "heightContentMode").text = "CONTENT_MODE_RAW"
    ET.SubElement(mwlp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(mwlp, "verticalAlignment").text = "VALIGN_TOP"
    ET.SubElement(meter_wrap, "Name").text = "PAN_VM_VolMeterWrap"
    mwc = ET.SubElement(meter_wrap, "Children")

    meter = make_el("Item", {"type": "UIMeter"})
    mlp = ET.SubElement(meter, "LayoutParams")
    ET.SubElement(mlp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(mlp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(mlp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(mlp, "verticalAlignment").text = "VALIGN_STRETCH"
    mlinks = ET.SubElement(ET.SubElement(meter, "BindingSet"), "LinkRequests")
    add_link_request(mlinks, "Value", "ViceMusic._volFloat")
    add_link_request(
        mlinks,
        "FillProperties.FillParameters.Color",
        "ViceMusic._tab",
        make_int_dict_converter({0: "COLOR_PINK", 1: "COLOR_APP_FITNESS_GREEN"}, "COLOR_PINK"),
    )
    ET.SubElement(meter, "Name").text = "METER_VM_Volume"
    fp = ET.SubElement(meter, "FillProperties")
    fpar = ET.SubElement(fp, "FillParameters", {"type": "rage__fwuiSolidColorParameters"})
    ET.SubElement(fpar, "Color").text = "COLOR_PINK"
    mrp = ET.SubElement(meter, "RadiusProperties")
    ET.SubElement(mrp, "RadiusX", {"value": "float:12.0"})
    ET.SubElement(mrp, "RadiusY", {"value": "float:12.0"})
    ET.SubElement(meter, "EnableTrack", {"value": "bool:false"})
    mwc.append(meter)
    vbsc.append(meter_wrap)

    vbc.append(vbstack)

    bc.append(
        wrap_focusable_card(
            "PRE_VM_NowPlayingCard",
            "VM_ACT_PLAY_PAUSE",
            [
                make_raw_text(
                    "TXT_VM_PlayPause",
                    "WIDGET_HEADER_TEXT",
                    "COLOR_VALUE_FITNESS_STRENGTH",
                    "Tocar / Pausar",
                ),
                make_raw_text(
                    "TXT_VM_NowHint",
                    "WIDGET_SUBHEADER_TEXT",
                    "COLOR_WHITE",
                    "Selecione uma faixa abaixo ou aperte aqui",
                ),
                vol_box,
            ],
        )
    )

    # 3. Musicas (MP3 & Spotify)
    bc.append(make_section_header("TXT_VM_SecTracks", "Músicas"))

    empty_card = make_el("Item", {"type": "rage__fwuiPanel"})
    eclp = ET.SubElement(empty_card, "LayoutParams")
    ET.SubElement(eclp, "widthContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(eclp, "heightContentMode").text = "CONTENT_MODE_AUTO"
    ET.SubElement(eclp, "horizontalAlignment").text = "HALIGN_STRETCH"
    elinks = ET.SubElement(ET.SubElement(empty_card, "BindingSet"), "LinkRequests")
    add_link_request(elinks, "Visible", "ViceMusic._isEmpty", make_bool_cmp_int_converter(1))
    ET.SubElement(empty_card, "Name").text = "PAN_VM_EmptyCard"
    ET.SubElement(empty_card, "Visible", {"value": "bool:false"})
    ecc = ET.SubElement(empty_card, "Children")
    ecbg = make_el("Item", {"type": "UIRectangle"})
    ecbglp = ET.SubElement(ecbg, "LayoutParams")
    ET.SubElement(ecbglp, "horizontalAlignment").text = "HALIGN_STRETCH"
    ET.SubElement(ecbglp, "verticalAlignment").text = "VALIGN_STRETCH"
    ET.SubElement(ecbg, "Name").text = "RECT_VM_EmptyBG"
    ET.SubElement(ecbg, "Color").text = "COLOR_APP_FITNESS_PRIMARY_BACKGROUND"
    ecrp = ET.SubElement(ecbg, "RadiusProperties")
    ET.SubElement(ecrp, "RadiusX", {"value": "float:14.0"})
    ET.SubElement(ecrp, "RadiusY", {"value": "float:14.0"})
    ecc.append(ecbg)
    ectxt = make_raw_text(
        "TXT_VM_Empty", "WIDGET_SUBHEADER_TEXT", "COLOR_WHITE", "Nenhuma música disponível"
    )
    ET.SubElement(ectxt.find("LayoutParams"), "leftMargin", {"value": "float:24.0"})
    ET.SubElement(ectxt.find("LayoutParams"), "topMargin", {"value": "float:24.0"})
    ET.SubElement(ectxt.find("LayoutParams"), "bottomMargin", {"value": "float:24.0"})
    ecc.append(ectxt)
    bc.append(empty_card)

    bc.append(
        build_track_list_stack(
            "STACK_VM_Mp3List",
            0,
            mp3_titles,
            "ViceMusic._mp3Count",
            "ViceMusic._mp3PlayingIdx",
            "PRE_VM_MP3",
            "VM_ACT_MP3",
        )
    )
    bc.append(
        build_track_list_stack(
            "STACK_VM_SpList",
            1,
            sp_titles,
            "ViceMusic._spCount",
            "ViceMusic._spPlayingIdx",
            "PRE_VM_SP",
            "VM_ACT_SP",
        )
    )

    # 4. Controles
    bc.append(wrap_focusable_card("PRE_VM_Next", "VM_ACT_NEXT", [
        make_raw_text("TXT_PRE_VM_Next", "WIDGET_HEADER_TEXT", "COLOR_WHITE", "Próxima Faixa")
    ]))
    bc.append(wrap_focusable_card("PRE_VM_Prev", "VM_ACT_PREV", [
        make_raw_text("TXT_PRE_VM_Prev", "WIDGET_HEADER_TEXT", "COLOR_WHITE", "Faixa Anterior")
    ]))
    bc.append(wrap_focusable_card("PRE_VM_VolUp", "VM_ACT_VOL_UP", [
        make_raw_text("TXT_PRE_VM_VolUp", "WIDGET_HEADER_TEXT", "COLOR_WHITE", "Volume +10%")
    ]))
    bc.append(wrap_focusable_card("PRE_VM_VolDown", "VM_ACT_VOL_DOWN", [
        make_raw_text("TXT_PRE_VM_VolDown", "WIDGET_HEADER_TEXT", "COLOR_WHITE", "Volume -10%")
    ]))
    bc.append(
        wrap_focusable_card(
            "PRE_VM_Shuffle",
            "VM_ACT_SHUFFLE",
            [
                make_stacked_panel(
                    "PAN_VM_ShuffleTitle",
                    [
                        make_raw_text(
                            "TXT_VM_ShufOff",
                            "WIDGET_HEADER_TEXT",
                            "COLOR_WHITE",
                            "Aleatório: Desligado",
                            vis_binding="ViceMusic._shuffle",
                            vis_eq=0,
                        ),
                        make_raw_text(
                            "TXT_VM_ShufOn",
                            "WIDGET_HEADER_TEXT",
                            "COLOR_APP_FITNESS_GREEN",
                            "Aleatório: Ligado",
                            vis_binding="ViceMusic._shuffle",
                            vis_eq=1,
                        ),
                    ],
                )
            ],
        )
    )
    bc.append(wrap_focusable_card("PRE_VM_Stop", "VM_ACT_STOP", [
        make_raw_text("TXT_PRE_VM_Stop", "WIDGET_HEADER_TEXT", "COLOR_WHITE", "Parar Música")
    ]))
    bc.append(wrap_focusable_card("PRE_VM_Rescan", "VM_ACT_RESCAN", [
        make_raw_text("TXT_PRE_VM_Rescan", "WIDGET_HEADER_TEXT", "COLOR_WHITE", "Atualizar Lista")
    ]))
    bc.append(wrap_focusable_card("PRE_VM_Close", "VM_ACT_CLOSE", [
        make_raw_text("TXT_PRE_VM_Close", "WIDGET_HEADER_TEXT", "COLOR_WHITE", "Voltar ao Início")
    ]))

    svc.append(body)
    ET.SubElement(sv, "ScrollBoundryBegin", {"value": "int:2"})
    ET.SubElement(sv, "MomentumType").text = "EASE_quadratic_EO"
    ET.SubElement(sv, "MomentumDurationId").text = "LONG_SMOOTH"
    ET.SubElement(sv, "EnableMasking", {"value": "bool:false"})
    children.append(sv)
    return screen


def build_homescreen_xml(mp3_titles: list[str], sp_titles: list[str]) -> None:
    if not SRC_HOMESCREEN.is_file():
        raise FileNotFoundError(f"Backup XML nao encontrado: {SRC_HOMESCREEN}")

    tree = ET.parse(SRC_HOMESCREEN)
    root = tree.getroot()
    uiscreen = root.find("UIScreen")
    if uiscreen is None:
        raise RuntimeError("Elemento UIScreen nao encontrado no XML base")

    top_children = uiscreen.find("Children")
    if top_children is None:
        raise RuntimeError("UIScreen/Children nao encontrado")

    grid_home = None
    for ch in top_children.findall("Item"):
        name_el = ch.find("Name")
        if name_el is not None and name_el.text == "GRD_HomeScreenContent":
            grid_home = ch
            break
    if grid_home is None:
        raise RuntimeError("GRD_HomeScreenContent nao encontrado")

    bs = grid_home.find("BindingSet")
    links = bs.find("LinkRequests")
    add_link_request(links, "Visible", "ViceMusic._screenMode", make_bool_cmp_int_converter(0))
    add_link_request(
        links,
        "BehaviorSet.Behaviors.navigable.Enabled",
        "ViceMusic._screenMode",
        make_bool_cmp_int_converter(0),
    )

    rows_el = grid_home.find("./SpecializedLayoutParams/rows")
    row_items = rows_el.findall("Item")
    if len(row_items) < 6:
        raise RuntimeError("Rows insuficientes em GRD_HomeScreenContent")
    if row_items[4].find("type") is None and len(row_items[4]) == 0:
        ET.SubElement(row_items[4], "type").text = "SIZING_TYPE_AUTO"

    home_children = grid_home.find("Children")
    wpan_idx = None
    for idx, ch in enumerate(list(home_children)):
        name_el = ch.find("Name")
        if name_el is not None and name_el.text == "WPAN_AppList":
            va = ch.find("./LayoutParams/verticalAlignment")
            if va is not None:
                va.text = "VALIGN_TOP"
            wpan_idx = idx
            break
    if wpan_idx is None:
        raise RuntimeError("WPAN_AppList nao encontrado")

    home_children.insert(wpan_idx + 1, build_homescreen_tile_container())
    top_children.append(build_vice_music_screen(mp3_titles, sp_titles))

    ET.indent(tree, space="  ")
    DST_HOMESCREEN.parent.mkdir(parents=True, exist_ok=True)
    tree.write(DST_HOMESCREEN, encoding="UTF-8", xml_declaration=True)


def run_vicerpf_check_and_pack() -> None:
    subprocess.run(
        [
            str(VICERPF_EXE),
            "mod",
            "check",
            str(GAME_DIR),
            str(MOD_FILES_DIR),
            "--names",
            str(NAMES_TXT),
        ],
        check=True,
    )
    OUT_RPF_DIR.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        [
            str(VICERPF_EXE),
            "mod",
            "pack",
            str(GAME_DIR),
            str(MOD_FILES_DIR),
            "-o",
            str(OUT_RPF_DIR),
            "--names",
            str(NAMES_TXT),
        ],
        check=True,
    )


def main() -> int:
    mp3_titles = scan_mp3_titles(20)
    sp_titles, sp_fetched = fetch_spotify_titles(20)
    print(f"[build_phone_ui] MP3 em mods\\musics\\: {len(mp3_titles)} slots preenchidos")
    print(f"[build_phone_ui] Spotify playlist prefetch: {sp_fetched} faixas carregadas")

    build_homescreen_xml(mp3_titles, sp_titles)
    print(f"[build_phone_ui] Gerado XML: {DST_HOMESCREEN}")
    run_vicerpf_check_and_pack()
    print(f"[build_phone_ui] Pack concluido em: {OUT_RPF_DIR / 'data.rpf'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
