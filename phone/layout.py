#!/usr/bin/env python3
"""FruityMusic: the radio's remote (a FruitBasket app: FruitBasket/docs/apps.md), after the iOS 7 Music app (as
FruitBasket after Cydia): an icon tab bar, a nav bar with the page's title, grouped tables. Dark, or light (the variant).
Pages (FruitBasket 0.2.0: 13 of them; page n is index n, app.c P_*): tabs 0 Now Playing, 1 Library, 2 Up Next, 3 Radio;
4 Settings (top right), 5 Sources; from the Library 6 Artists, 8 Albums, 9 Songs; 10 an artist (its albums: app.c opens it
with phone_page), 11 an album (its tracks), 12 the same from an artist (so Back goes there); 7 About.
Values (app.c):
  INT(0) / INT(1): the track's elapsed / length ms (Settings: the controller delay and its max)
  INT(2) (STATE): bit 0 playing, 1 shuffle, 2 Triangle opens us, 3 the home screen widget, 4 radio on foot, 5 the controller in
         the car, 6 pocket radio, 7 the car: the controller alone
  TEXT(0) title, TEXT(1) artist (also the home screen card's)
  lists (Browse, Up Next, Radio, Sources): TEXT(2) the rows' first lines (white), TEXT(3) their second lines (gray), TEXT(5)
         the right column (a track's length, >, "Playing"); "~n~" between lines, the range line under the rows
  Now Playing: TEXT(2) where it plays, TEXT(4) the volume; Library: TEXT(2) what the sources have; an artist / album: TEXT(4)
         its title; an album: TEXT(6) its name, TEXT(7) artist · tracks;
  Settings: TEXT(2) the sources, TEXT(4) the controller delay, TEXT(5) on foot's output"""
import os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.environ.get('FRUITBASKET') or os.path.join(HERE, '../FruitBasket'), 'sdk/layout'))   # the SDK
from phonekit import App
from phonekit.app import text_w
from phonekit.ui import *
import phonekit.ui as ui
from author import ABOUT, CREDITS

K = 2.7
def pt(v): return int(round(v * K))
DARK = dict(BG='COLOR_PURE_BLACK', CELL='COLOR_BACKGROUND_XDARK', HAIR='COLOR_GRAY_XDARK', HILITE='COLOR_GRAY_XDARK',
            INK='COLOR_PURE_WHITE', GRAY='COLOR_TEXT_LIGHT_EMPHASIS_MEDIUM', DIM='COLOR_TEXT_LIGHT_EMPHASIS_LOW')
LIGHT = dict(BG='COLOR_BACKGROUND_LIGHT', CELL='COLOR_PURE_WHITE', HAIR='COLOR_GRAY_XLIGHT', HILITE='COLOR_GRAY_XXLIGHT',
             INK='COLOR_PURE_BLACK', GRAY='COLOR_TEXT_DARK_EMPHASIS_MEDIUM', DIM='COLOR_TEXT_DARK_EMPHASIS_MEDIUM')
ACCENT = 'COLOR_PHONE_OS_RED'   # (the game's own phone apps use it)
TAB_GRAY = 'COLOR_GRAY_MID'
globals().update(DARK)
DARK_ON = True

ART = 'audio_mix_the_vault'   # The Vault's wheel icon: the radio paints the current track's cover into it
STATE = INT(2)
V8 = range(256)
def bit(b, on=True): return [v for v in V8 if bool(v & b) == on]
PLAYING, PAUSED, SHUF_ON, SHUF_OFF, TRI_ON, WIDGET_ON = bit(1), bit(1, False), bit(2), bit(2, False), bit(4), bit(8)

NOW, LIBRARY, UPNEXT, RADIO, SETTINGS, SOURCES, ARTISTS, ALBUMS, SONGS, ARTIST, ALBUM, ARTALBUM = 0, 1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 12
assert ui.ABOUT == 7
TITLES = {NOW: 'Now Playing', LIBRARY: 'Library', UPNEXT: 'Up Next', RADIO: 'Radio', SETTINGS: 'Settings', SOURCES: 'Sources',
          ARTISTS: 'Artists', ALBUMS: 'Albums', SONGS: 'Songs'}
UNDER_LIBRARY = [ARTISTS, ALBUMS, SONGS, ARTIST, ALBUM, ARTALBUM, SOURCES]
PARENTS = {ARTISTS: LIBRARY, ALBUMS: LIBRARY, SONGS: LIBRARY, ARTIST: ARTISTS, ALBUM: ALBUMS, ARTALBUM: ARTIST, SETTINGS: UP, SOURCES: UP}
BACK_TEXT = {ARTISTS: 'Library', ALBUMS: 'Library', SONGS: 'Library', ARTIST: 'Artists', ALBUM: 'Albums', ARTALBUM: 'Artist'}
TABS = [(NOW, 'Now Playing', 'now'), (LIBRARY, 'Library', 'library'), (UPNEXT, 'Up Next', 'upnext'), (RADIO, 'Radio', 'radio')]
TAB_H = pt(49)
ROWS = 6                      # list rows (app.c ROWS)
LIST_PT = 36; LINE = 48       # a line of game text is ~1.34 x the point size
ROW_H = 2 * LINE + 24         # title, its second line, a gap
W = 864
X = pt(15)                    # the left inset of cells and rows

# ---- drawn icons (white masks, tinted where used) ----
def glyph(kind):
    from PIL import Image, ImageDraw
    S = 512; im = Image.new('RGBA', (S, S), (0, 0, 0, 0)); d = ImageDraw.Draw(im); w = (255, 255, 255, 255); L = 34
    if kind == 'now':          # a play triangle in a circle
        d.ellipse((60, 60, 452, 452), outline=w, width=L)
        d.polygon([(206, 156), (206, 356), (366, 256)], fill=w)
    elif kind == 'library':    # three records on a shelf and a leaning one
        for x in (96, 176, 256):
            d.rounded_rectangle((x, 96, x + 52, 416), 14, fill=w)
        d.polygon([(330, 120), (378, 106), (446, 404), (398, 418)], fill=w)
    elif kind == 'upnext':     # list lines, the first with a play mark
        d.polygon([(70, 96), (70, 200), (150, 148)], fill=w)
        for y in (148, 256, 364):
            d.rounded_rectangle((190 if y == 148 else 80, y - 18, 440, y + 18), 18, fill=w)
    elif kind == 'radio':      # a mast and its waves
        d.ellipse((222, 222, 290, 290), fill=w)
        for r in (110, 190):
            d.arc((256 - r, 256 - r, 256 + r, 256 + r), 140, 220, fill=w, width=L)
            d.arc((256 - r, 256 - r, 256 + r, 256 + r), -40, 40, fill=w, width=L)
        d.line([(256, 290), (256, 450)], fill=w, width=L)
    elif kind == 'back':       # a chevron
        d.line([(330, 80), (160, 256), (330, 432)], fill=w, width=48, joint='curve')
    elif kind == 'shuffle':    # two crossing arrows
        d.line([(70, 150), (180, 150), (330, 362), (400, 362)], fill=w, width=L, joint='curve')
        d.line([(70, 362), (180, 362), (330, 150), (400, 150)], fill=w, width=L, joint='curve')
        for y in (150, 362): d.polygon([(390, y - 54), (390, y + 54), (460, y)], fill=w)
    return im

# ---- the tab bar (iOS 7: icons over names, the current one in the accent; a page under a tab lights its tab) ----
def tab_bar():
    w = W // len(TABS); items = []
    for i, (page, name, kind) in enumerate(TABS):
        cur = [page] + (UNDER_LIBRARY if page == LIBRARY else [])
        def look(on): return [image('IMG_Tab', app.picture(glyph(kind), 128, fit=True), LP(pt(28), pt(28), ha='HALIGN_CENTER', m=(0, pt(5), 0, 0)), color=ACCENT if on else TAB_GRAY),
                              label('TXT_Tab', name, 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_CENTER', va='VALIGN_BOTTOM', m=(0, 0, 0, pt(3))), color=ACCENT if on else TAB_GRAY, size=pt(10))]
        on = panel('PAN_On', look(True), FILL(), binding=bind_alpha(PAGE(), {p: 100 for p in cur}, default=0))
        items.append(panel('TAB_%d' % i, [rect('RECT_Hilite', color=HILITE, lp=FILL(), binding=focus_binding())] + look(False) + [on], LP(w, TAB_H), page_link(page)))
    tabs = stack('STACK_Tabs', items, LP(ha='HALIGN_CENTER'), horizontal=True, padding=0, behaviors=[row_nav(restore=True)])
    return [panel('PAN_TabBar', [rect('RECT_TabBg', color=CELL, lp=FILL()), rect('RECT_TabTop', color=HAIR, lp=LP(h=3)), tabs], LP(h=TAB_H, va='VALIGN_BOTTOM'))]

# ---- the nav bar: the title; Settings on the right of the tabs, Back on the left of the pages under them ----
def nav_btn(name, text_, beh, left=True, chevron=False):
    n = app.current_page; size = pt(17)
    k = [rect('RECT_Hilite', color=HILITE, radius=24, lp=FILL(), binding=focus_binding())]
    if chevron: k.append(image('IMG_Back', app.picture(glyph('back'), 128, fit=True), LP(pt(12), pt(18), ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(pt(5), 0, 0, 0)), color=ACCENT))
    k.append(label('TXT_' + name, text_, 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT' if chevron else 'HALIGN_CENTER', va='VALIGN_CENTER', m=(pt(21) if chevron else 0, 0, 0, 0)), color=ACCENT, size=size))
    w = int(text_w(text_, size)) + (pt(27) if chevron else pt(16))
    btn = panel('BTN_%s_%d' % (name, n), k, LP(w, 80), beh)
    return stack('STACK_Bar', [btn], LP(ha='HALIGN_LEFT' if left else 'HALIGN_RIGHT', va='VALIGN_CENTER', m=(pt(6), 0, 0, 0) if left else (0, 0, pt(6), 0)), horizontal=True, padding=0, behaviors=[row_nav()])
def nav_items():
    n = app.current_page
    if n in (ARTIST, ALBUM, ARTALBUM):   # the artist / album (app.c: TEXT(4))
        title = label('TXT_Title', ' ', 'WIDGET_HEADER_TEXT', LP(W - 2 * pt(80), ha='HALIGN_CENTER', va='VALIGN_CENTER'), color=INK, size=44, halign='CENTER',
                      behaviors=[marquee()], binding=bind_text(TEXT(4)))
    else: title = label('TXT_Title', TITLES.get(n, 'About'), 'WIDGET_HEADER_TEXT', CENTER(), color=INK, size=44)
    out = [title]
    if n in PARENTS or n == ui.ABOUT:
        up = PARENTS.get(n, UP)
        out.append(nav_btn('Back', BACK_TEXT.get(n, 'Back'), [focusable(), selectable(UP if up == UP else goto(up))], chevron=True))
    else: out.append(nav_btn('Settings', 'Settings', page_link(SETTINGS, n), left=False))
    return out

def hair(name, lp=None): return rect(name, color=HAIR, lp=lp or LP(h=3))
def header(t): return label('TXT_Section', t.upper(), 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', m=(X, pt(20), 0, pt(7))), color=GRAY, size=pt(13))
def footnote(t, binding=None):
    return label('TXT_Foot', t, 'WIDGET_SUBHEADER_TEXT', LP(W - 2 * X, ha='HALIGN_LEFT', m=(X, pt(7), 0, 0)), color=GRAY, size=pt(12), wrap=True, binding=binding)
def cell(name, text_, value=None, chevron=False, behaviors=None, sep=True, extra=(), sub_binding=None):
    """A grouped-table row: text (a gray second line bound to sub_binding), a gray value on the right, >."""
    h = pt(58) if sub_binding else pt(46)
    k = [rect('RECT_Cell', color=CELL, lp=FILL()), rect('RECT_Hilite', color=HILITE, lp=FILL(), binding=focus_binding())]
    if sub_binding:
        k += [label('TXT_Cell', text_, 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', m=(X, pt(8), pt(30), 0)), color=INK, size=pt(17)),
              label('TXT_Sub', ' ', 'WIDGET_SUBHEADER_TEXT', LP(W - X - pt(40), ha='HALIGN_LEFT', va='VALIGN_BOTTOM', m=(X, 0, pt(30), pt(8))), color=GRAY, size=pt(12),
                    behaviors=[marquee()], binding=sub_binding)]
    else: k.append(label('TXT_Cell', text_, 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(X, 0, pt(30), 0)), color=INK, size=pt(17)))
    if value: k.append(label('TXT_Value', value, 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, pt(32) if chevron else X, 0)), color=GRAY, size=pt(17)))
    if chevron: k.append(label('TXT_Chevron', '›', 'WIDGET_HEADER_TEXT', LP(ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, X, 0)), color=DIM, size=pt(22)))
    k += list(extra)
    if sep: k.append(hair('RECT_Sep', LP(h=3, va='VALIGN_BOTTOM', m=(X, 0, 0, 0))))
    return panel(name, k, LP(h=h), behaviors or [focusable()])
def group(name, rows):
    """A grouped section: hairline, rows (the last built with sep=False), hairline; Up / Down through it."""
    return stack('GRP_' + name, [hair('RECT_Top')] + rows + [hair('RECT_Bottom')], LP(), padding=0, behaviors=[nav(None)])
def boxed(name, row):
    """A widget row (stepper, slider) on a cell's background."""
    return panel('BOX_' + name, [rect('RECT_Cell', color=CELL, lp=FILL()), row], LP(h=pt(46) + 16))

ICON = os.environ.get('FF_ICON') or os.path.join(HERE, 'icon.png')
app = App(name='FruityMusic', slug='fruityfish', glyph='NOTIFICATION_HEADPHONES', icon=ICON, card=True, card_art=ART, card_controls=True,
          title=' ', header_style='WIDGET_HEADER_TEXT', header_color=INK, header_bg=CELL, background=lambda n: BG if n == NOW else BG,
          header_items=nav_items, footer_items=tab_bar, footer_height=TAB_H, tab_hotkey=len(TABS),
          about=ABOUT, credits=CREDITS, credits_color=GRAY, no_credits=(NOW,),
          parents=PARENTS, version='0.2',
          changes='FruityMusic: Plex and local files besides Jellyfin; albums and artists; a new look',
          requires=[('FruityMusic radio', 'github.com/hadobedo/FruityFish')],   # (+ FruitBasket 0.2.0: the build adds it)
          depends=['fruityfish_radio'],   # the radio payload (repo/fruitymusic.json: ../FruityFish). Slugs kept from 0.1: installs update in place
          description='Your music on the radio: Jellyfin, Plex, files on the console or a USB drive')

@app.variant
def light(on):
    globals().update(LIGHT if on else DARK); globals()['DARK_ON'] = not on
    app.header_color = app.header_text_color = INK; app.header_bg = CELL; app.credits_color = GRAY

# ---- Now Playing: the cover, title and artist, the time, the transport, where it plays, shuffle and volume ----
def round_btn(ev, size, content, bg=None):
    return panel('BTN_' + ev, [rect('RECT_Hilite', color=HILITE, radius=size // 2, lp=FILL(), binding=focus_binding())] +
                 ([rect('RECT_Bg', color=bg, radius=size // 2, lp=CENTER(size - 24, size - 24))] if bg else []) + [content],
                 LP(size, size, va='VALIGN_CENTER'), [focusable(), selectable(event(ev))])
def skip_glyph(back, color):
    tri = image('IMG_Tri', 'audio_play', CENTER(64, 64), color=color, flip=back)
    bar = rect('RECT_Bar', color=color, radius=4, lp=CENTER(10, 52))
    return stack('STACK_Glyph', [bar, tri] if back else [tri, bar], CENTER(), horizontal=True, padding=0)
def playpause():
    pause = stack('STACK_Pause', [rect('RECT_PauseBar', color='COLOR_PURE_WHITE', radius=5, lp=CENTER(20, 68)) for _ in range(2)],
                  CENTER(), horizontal=True, padding=20, binding=bind_alpha(STATE, {v: 100 for v in PLAYING}, default=0))
    play = image('IMG_Play', 'audio_play', CENTER(84, 84, m=(10, 0, 0, 0)), color='COLOR_PURE_WHITE',   # (a texture: fades, never hidden)
                 binding=bind_alpha(STATE, {v: 100 for v in PAUSED}, default=0))
    return panel('PAN_PlayPause', [pause, play], CENTER())
@app.screen
def now_playing():
    A = 440
    art = panel('PAN_Art', [rect('RECT_ArtBg', color=CELL, radius=28), image('IMG_Art', ART, CENTER(A, A))], LP(A, A, ha='HALIGN_CENTER', m=(0, 12, 0, 0)))
    title = label('TXT_Title', ' ', 'WIDGET_HEADER_TEXT', LP(700, ha='HALIGN_CENTER', m=(0, 16, 0, 0)), color=INK, size=46,
                  behaviors=[marquee()], halign='CENTER', binding=bind_text(TEXT(0)))
    artist = label('TXT_Artist', ' ', 'WIDGET_SUBHEADER_TEXT', LP(700, ha='HALIGN_CENTER'), color=ACCENT, size=38,
                   behaviors=[marquee()], halign='CENTER', binding=bind_text(TEXT(1)))
    progress = meter('METER_Progress', 700, 8, color=ACCENT, binding=bind_meter(INT(0), INT(1)))
    times = panel('PAN_Times', [
        label('TXT_Elapsed', ' ', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT'), color=GRAY, size=30, binding=bind('RawText', INT(0), time=True)),
        label('TXT_Remaining', ' ', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_RIGHT'), color=GRAY, size=30, binding=bind('RawText', INT(1), time=True))],
        LP(700, ha='HALIGN_CENTER'))
    transport = stack('STACK_Transport', [round_btn('FF_PREV', 150, skip_glyph(True, INK)),
                                          round_btn('FF_PLAYPAUSE', 190, playpause(), bg=ACCENT),
                                          round_btn('FF_NEXT', 150, skip_glyph(False, INK))],
                      LP(ha='HALIGN_CENTER', m=(0, 4, 0, 0)), horizontal=True, padding=56, behaviors=[row_nav()])
    status = label('TXT_Status', ' ', 'WIDGET_SUBHEADER_TEXT', LP(700, ha='HALIGN_CENTER'), color=GRAY, size=28,
                   behaviors=[marquee()], halign='CENTER', binding=bind_text(TEXT(2)))
    # shuffle (the accent while on) and the volume on foot, in a cell each
    shuf_look = panel('PAN_Shuffle', [image('IMG_Shuf%d' % i, app.picture(glyph('shuffle'), 128, fit=True), LP(pt(18), pt(18), ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, X, 0)),
                                            color=c, binding=bind_alpha(STATE, {v: 100 for v in on}, default=0)) for i, (c, on) in enumerate([(DIM, SHUF_OFF), (ACCENT, SHUF_ON)])], FILL())
    shuf = cell('CELL_Shuffle', 'Shuffle', behaviors=[focusable(), selectable(event('FF_SHUFFLE'))], extra=[shuf_look])
    vol = boxed('Vol', stepper('Volume', 'FF_VOL', 'Volume on foot', binding=bind_text(TEXT(4)), w=W - 2 * X, h=pt(46), vw=200))
    rows = group('NowRows', [shuf, vol])
    return stack('STACK_Now', [art, title, artist, progress, times, transport, status, rows], LP(), padding=6)

# ---- lists (Browse, Up Next, Radio, Sources): ROWS focusable rows over three text columns ----
def list_rows(add, n=ROWS):
    """ROWS rows: Cross posts FF_ROW<i> (play / open / tune / turn on); with add, each has a + on the right (FF_ADD<i>:
    queue it). Under the rows the range line (in TEXT(2)), then < Page > for more."""
    p = app.current_page; rows = []; rw = W - (ROW_H + 8 if add else 0)
    for i in range(n):
        k = [rect('RECT_RowHi', color=HILITE, lp=FILL(), binding=focus_binding()), hair('RECT_Sep', LP(h=3, va='VALIGN_BOTTOM', m=(X, 0, 0, 0)))]
        rowb = panel('BTN_Row_%d_%d' % (p, i), k, LP(rw, ROW_H), [focusable(), selectable(event('FF_ROW%d' % i))])
        if add:
            plus = panel('BTN_Add_%d_%d' % (p, i), [rect('RECT_AddHi', color=HILITE, radius=ROW_H // 2, lp=CENTER(88, 88), binding=focus_binding()),
                                                   label('TXT_Add', '+', 'WIDGET_HEADER_TEXT', CENTER(), color=ACCENT, size=56)],
                         LP(ROW_H, ROW_H), [focusable(), selectable(event('FF_ADD%d' % i))])
            rows.append(stack('STACK_Row%d' % i, [rowb, plus], LP(W, ROW_H), horizontal=True, padding=8, behaviors=[row_nav()]))
        else: rows.append(rowb)
    col = stack('STACK_Rows', rows, LP(W, ROW_H * n, va='VALIGN_TOP'), padding=0, behaviors=[nav(None)])
    def text(name, color, t, ha='LEFT', w=None, top=12, size=LIST_PT):
        return label(name, ' ', 'WIDGET_SUBHEADER_TEXT', LP(w or rw - 2 * X, ha='HALIGN_LEFT', va='VALIGN_TOP', m=(X, top, 0, 0)),
                     color=color, size=size, halign=ha, binding=bind_text(TEXT(t)))
    lst = panel('PAN_List', [rect('RECT_ListBg', color=CELL, lp=LP(W, ROW_H * n)), col, text('TXT_Rows', INK, 2), text('TXT_Rows2', GRAY, 3),
                             text('TXT_Right', GRAY, 5, ha='RIGHT')], LP(W, ROW_H * n + (2 * LINE + 24 if n > 3 else 0)))   # (the range line under a list)
    pg = stack('STACK_Paging', [stepper('Page', 'FF_PAGE', text='More', w=360, h=88, minus='‹', plus='›')], LP(ha='HALIGN_CENTER'),
               horizontal=True, padding=0, behaviors=[row_nav()])
    return [hair('RECT_ListTop'), lst, pg]

# ---- the Library's lists: Artists, Albums, Songs; an artist's albums; an album's tracks (with Play / Add on top) ----
def browse_page(name, add): return stack('STACK_' + name, list_rows(add), LP(m=(0, 8, 0, 0)), padding=0)
for _p, _n, _add in ((ARTISTS, 'Artists', False), (ALBUMS, 'Albums', True), (SONGS, 'Songs', True), (ARTIST, 'Artist', True)):
    app.page(_p)((lambda n, add: lambda: browse_page(n, add))(_n, _add))
ALBUM_ROWS = 5                # (app.c ALBUM_ROWS: the album's head takes a row's room)
def album_page():
    p = app.current_page
    def pill(ev, text_, bg):
        return panel('BTN_%s_%d' % (ev, p), [rect('RECT_Hilite', color=HILITE, radius=44, lp=FILL(), binding=focus_binding()),
                                              rect('RECT_Pill', color=bg, radius=36, lp=CENTER(300, 72)),
                                              label('TXT_Pill', text_, 'WIDGET_SUBHEADER_TEXT', CENTER(), color='COLOR_PURE_WHITE' if bg == ACCENT else ACCENT, size=34)],
                     LP(316, 88), [focusable(), selectable(event(ev))])
    head = panel('PAN_AlbumHead', [rect('RECT_HeadBg', color=CELL, lp=FILL()),
        label('TXT_AlbumName', ' ', 'WIDGET_HEADER_TEXT', LP(W - 2 * X, ha='HALIGN_LEFT', m=(X, 14, X, 0)), color=INK, size=44, behaviors=[marquee()], binding=bind_text(TEXT(6))),
        label('TXT_AlbumBy', ' ', 'WIDGET_SUBHEADER_TEXT', LP(W - 2 * X, ha='HALIGN_LEFT', m=(X, 74, X, 0)), color=ACCENT, size=32, behaviors=[marquee()], binding=bind_text(TEXT(7))),
        stack('STACK_AlbumBtns', [pill('FF_PLAYALL', 'Play', ACCENT), pill('FF_QUEUEALL', 'Add to Up Next', HILITE)], LP(ha='HALIGN_LEFT', va='VALIGN_BOTTOM', m=(X - 8, 0, 0, 10)),
              horizontal=True, padding=16, behaviors=[row_nav()])], LP(W, 228))
    return stack('STACK_Album', [head] + list_rows(True, ALBUM_ROWS), LP(m=(0, 8, 0, 0)), padding=0)
app.page(ALBUM)(album_page); app.page(ARTALBUM)(album_page)

@app.page(UPNEXT)
def up_next():
    return stack('STACK_UpNext', list_rows(False), LP(m=(0, 8, 0, 0)), padding=0)

@app.page(RADIO)
def radio_page():
    """The game's radio stations (the wheel's order): Cross tunes the vehicle's radio (on foot: the on-foot radio)."""
    return stack('STACK_Radio', list_rows(False), LP(m=(0, 8, 0, 0)), padding=0)

# ---- Library: Artists, Albums, Songs (their pages), the sources ----
@app.page(LIBRARY)
def library():
    def cat(page, name, last=False):
        return cell('CELL_%s' % name, name, chevron=True, sep=not last, behaviors=[focusable(), selectable(goto(page))])
    browse_g = group('Browse', [cat(ARTISTS, 'Artists'), cat(ALBUMS, 'Albums'), cat(SONGS, 'Songs', True)])
    src = group('Src', [cell('CELL_Sources', 'Music sources', chevron=True, behaviors=[focusable(), selectable(goto(SOURCES))], sub_binding=bind_text(TEXT(2))),
                        cell('CELL_Refresh', 'Refresh library', sep=False, behaviors=[focusable(), selectable(event('FF_REFRESH'))])])
    return stack('STACK_Library', [header('Browse'), browse_g, header('Where the music comes from'), src,
                                   footnote('Refresh loads every source again: new albums on a server, new files on the console or a USB drive.')], LP(), padding=0)

# ---- Settings: where it plays, the app's switches, about ----
def switch_cell(name, text_, ev, on, sep=True, static=None):
    """A cell with an on / off switch: on = the STATE values it's on for (static: always on / off in this build)."""
    sw = switch('Sw', (lambda: bind_alpha(STATE, {v: 100 for v in on}, default=0)) if static is None else (lambda: bind_alpha(STATE, {}, default=100 if static else 0)),
                on_color=ACCENT, lp=LP(96, 56, ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, X, 0)))
    return cell('CELL_' + name, text_, sep=sep, behaviors=[focusable(), selectable(event(ev)), adjustable(ev)], extra=[sw])
def car_row():
    """In a vehicle: TV, TV + Controller, Controller (three labels shown by STATE bits 5 and 7, inside the stepper)."""
    choices = [('Tv', 'TV', [v for v in V8 if not v & 32]), ('Both', 'TV + Controller', [v for v in V8 if v & 32 and not v & 128]),
               ('Pad', 'Controller', [v for v in V8 if v & 32 and v & 128])]
    labels = [label('TXT_CarOut%s' % n, t, 'WIDGET_SUBHEADER_TEXT', LP(300, ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, 76, 0)),
                    color=INK, size=34, halign='CENTER', binding=bind_alpha(STATE, {v: 100 for v in on}, default=0)) for n, t, on in choices]
    return stepper('CarOut', 'FF_PADCAR', 'In a vehicle', text=' ', vw=300, w=W - 2 * X, minus='‹', plus='›', extra=labels)
@app.page(SETTINGS)
def settings():
    plays = [boxed('Foot', stepper('FootOut', 'FF_FOOTOUT', 'On foot', binding=bind_text(TEXT(5)), vw=300, w=W - 2 * X, minus='‹', plus='›')),
             hair('RECT_Sep'), boxed('Car', car_row()), hair('RECT_Sep'),
             panel('BOX_Delay', [rect('RECT_Cell', color=CELL, lp=FILL()),
                                 slider('Delay', 'FF_SYNC', 'Controller delay', INT(0), INT(1), binding=bind_text(TEXT(4)), hint='Tap for 1 ms · hold to go faster')], LP(h=pt(70)))]
    app_rows = [switch_cell('Triangle', 'Triangle opens FruityMusic', 'FF_TRIANGLE', TRI_ON),
                switch_cell('Widget', 'Home screen widget', 'FF_WIDGET', WIDGET_ON),
                switch_cell('Dark', 'Dark mode', 'FF_DARK', None, sep=False, static=DARK_ON)]
    about = [cell('CELL_Sources', 'Music sources', chevron=True, behaviors=[focusable(), selectable(goto(SOURCES))], sub_binding=bind_text(TEXT(2))),
             cell('CELL_About', 'About FruityMusic', value='v' + app.version, chevron=True, sep=False, behaviors=[focusable(), selectable(goto(ui.ABOUT))])]
    return stack('STACK_Settings', [header('Where the music plays'), group('Plays', plays), header('App'), group('App', app_rows),
                                    header('FruityMusic'), group('About', about)], LP(), padding=0)

# ---- Sources: a row each (Cross: on / off), then sign-in in the PS5 browser ----
@app.page(SOURCES)
def sources():
    sign = group('Sign', [cell('CELL_Sign', 'Sign in & manage', chevron=True, sep=False, behaviors=[focusable(), selectable(event('FF_REFRESH'))])])
    return stack('STACK_Sources', [header('Cross turns a source on or off')] + list_rows(False, 3)[:2] + [header(' '), sign,
                                   footnote('Sign in opens the PS5 browser: a Jellyfin server, a Plex account (plex.tv/link) or a Plex '
                                            'server\'s address. Local files: MP3, FLAC, WAV or Ogg in /data/fruitymusic/music or a music '
                                            'folder on a USB drive. PS button to come back.')], LP(), padding=0)

if __name__ == '__main__':
    app.main()
