#!/usr/bin/env python3
"""FruityFish: the radio's remote (a FruitBasket app: FruitBasket/docs/apps.md). Pages: 0 Now Playing, 1 Up Next (the
queue, then what plays after), 2 Library (Songs / Albums / Artists, a < > row: Cross plays or opens, + queues; inside
an artist or album a Back row first), 3 Radio (the game's stations; Cross tunes the vehicle), tab bar at the bottom;
4 Settings; 5 Sources (from Settings: Jellyfin, Plex, Local files; Cross turns one on or off).
Values (set by app.c): INT(0) elapsed ms, INT(1) length ms, INT(2) bit 0 playing, bit 1 shuffle, bit 2 Triangle opens us,
bit 3 the home screen widget is shown;
TEXT(0) title, TEXT(1) artist; the list of the page on screen in two labels over each other, "~n~" between lines:
TEXT(2) white (per row "title~n~ ", then a blank line and the range line), TEXT(3) grey (per row " ~n~artist"). Inline
color codes (~c~, ~m~, ~COLOR_GREY~...) did not change the color on the console, and shifted the rows."""
import os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(os.environ.get('FRUITBASKET') or os.path.join(HERE, '../FruitBasket'), 'sdk/layout'))   # the SDK
from phonekit import App
from phonekit.ui import *
import phonekit.ui as ui
from author import ABOUT, CREDITS

ART = 'audio_mix_the_vault'   # The Vault's wheel icon: the radio paints the current track's cover into it
ACCENT = 'COLOR_THEME_ACCENT_PRIMARY'; CARD = 'COLOR_GRAY_XDARK'; MUTED = 'COLOR_TEXT_LIGHT_EMPHASIS_LOW'
MED = 'COLOR_TEXT_LIGHT_EMPHASIS_MEDIUM'; WHITE = 'COLOR_PURE_WHITE'
STATE = INT(2)                # bit 0 playing, bit 1 shuffle, bit 2 Triangle on the home screen opens FruityFish, bit 3 widget shown,
                              # bit 5 controller speaker in the car (bit 4: radio on foot, set; no switch shows it),
                              # bit 6 pocket radio (Now Playing shows the game station the car plays), bit 7 the car: the controller
                              # alone (the TV silent; bit 5 set too)
def bit(b, on=True): return [v for v in range(256) if bool(v & b) == on]   # the values where one bit of STATE is (not) set
PLAYING, PAUSED, SHUF_ON, SHUF_OFF, TRI_ON, TRI_OFF = bit(1), bit(1, False), bit(2), bit(2, False), bit(4), bit(4, False)
WIDGET_ON, FOOT_ON, PADCAR_ON, POCKET_ON = bit(8), bit(16), bit(32), bit(64)

TABS = ['Now Playing', 'Up Next', 'Library', 'Radio']
TAB_H = 120
ROWS = 7                      # list rows per screen (app.c ROWS)
# The list is one label (TEXT(2), two lines per row: title, artist) over ROWS focusable rows, so a row must be exactly
# two of its lines tall. A line of game text is ~1.34 x the point size (measured on the console: 51 units at 38 pt).
LIST_PT = 38
LINE = 51
ROW_H = 2 * LINE
W = 800                       # list width

def tab_bar():
    """Now Playing / Up Next / Library: text tabs, the current one in the accent color; entering the bar lands on it."""
    w = 864 // len(TABS); items = []
    for i, t in enumerate(TABS):
        cur = app.current_page == i
        mark = [rect('RECT_TabMark', color=ACCENT, lp=LP(w - 120, 6, ha='HALIGN_CENTER', va='VALIGN_TOP'))] if cur else []   # (none on the
        look = [rect('RECT_TabHi', color=CARD, lp=FILL(), binding=focus_binding())] + mark + [                   # others: the bar's line shows)
                label('TXT_Tab', t, 'WIDGET_SUBHEADER_TEXT', CENTER(), color=WHITE if cur else MUTED, size=30)]
        items.append(panel('TAB_%d_%d' % (app.current_page, i), look, LP(w, TAB_H), page_link(i, app.current_page)))
    sf = set_focus(app.current_page) if app.current_page < len(TABS) else None
    tabs = stack('STACK_Tabs', items, LP(ha='HALIGN_CENTER'), horizontal=True, padding=0,
                 behaviors=[row_nav(restore=True)] + ([sf[0]] if sf else []), binding=sf[1] if sf else None)
    return [panel('PAN_TabBar', [rect('RECT_TabBg', color='COLOR_BACKGROUND_XDARK', lp=FILL()),
                                 rect('RECT_TabTop', color=CARD, lp=LP(h=2)), tabs], LP(h=TAB_H, va='VALIGN_BOTTOM'))]

# The icon: icon.png (our own J on a purple gradient; not Jellyfin's logo - see their branding rules), or FF_ICON

SETTINGS = 4                  # the Settings page (top right; not a tab)
SOURCES = 5                   # the sources (from Settings)
def header_items():
    """About at the top left, Settings at the top right; Back on those two pages."""
    p = app.current_page
    if p in (ui.ABOUT, SETTINGS, SOURCES): return [app.back_button()]
    st = panel('BTN_Settings_%d' % p, [rect('RECT_Focus', style='WIDGET_FOCUS_ADORNMENT', radius=24, binding=focus_binding()),
               label('TXT_Settings', 'Settings', 'WIDGET_SUBHEADER_TEXT', CENTER(), color=app.header_text_color, size=40)],
               LP(200, 80, va='VALIGN_CENTER'), page_link(SETTINGS, p))
    # a horizontal stack (Left / Right step through a stack's children; in a panel, and by position, Right from About found nothing)
    gap = rect('RECT_HeaderGap', color='COLOR_PURE_BLACK', alpha=0, lp=LP(864 - 8 - 180 - 200 - 8, 80))
    return [stack('STACK_HeaderRow_%d' % p, [app.about_button(), gap, st], LP(h=80, va='VALIGN_CENTER'), horizontal=True, padding=0, behaviors=[row_nav()])]

ICON = os.environ.get('FF_ICON') or os.path.join(os.path.dirname(os.path.abspath(__file__)), 'icon.png')
app = App(name='FruityFish', slug='fruityfish', glyph='NOTIFICATION_HEADPHONES', icon=ICON, card=True, card_art=ART, card_controls=True,
          about=ABOUT, header_items=lambda: header_items(), parents={SETTINGS: 0, SOURCES: SETTINGS}, credits=CREDITS, version='0.1', changes='First release', footer_items=tab_bar, footer_height=TAB_H, tab_hotkey=len(TABS),
          requires=[('FruityFish radio', 'github.com/hadobedo/FruityFish')],
          depends=['fruityfish_radio'],   # the radio payload (repo/fruityfish.json: ../FruityFish)
          description='Your music (Jellyfin, Plex, local files) on the radio')

def skip_glyph(back):          # |< or >| from the game's play triangle and a bar
    tri = image('IMG_Tri', 'audio_play', CENTER(64, 64), color=WHITE, flip=back)
    bar = rect('RECT_Bar', color=WHITE, radius=4, lp=CENTER(10, 52))
    return stack('STACK_Glyph', [bar, tri] if back else [tri, bar], CENTER(), horizontal=True, padding=0)
def playpause():               # pause bars while playing, play triangle while paused
    pause = stack('STACK_Pause', [rect('RECT_PauseBar', color='COLOR_PURE_BLACK', radius=5, lp=CENTER(20, 68)) for _ in range(2)],
                  CENTER(), horizontal=True, padding=20, binding=bind_alpha(STATE, {v: 100 for v in PLAYING}, default=0))
    # The play triangle is a texture: an image inside a panel that starts hidden never gets its texture (blank button),
    # so it stays in the tree and fades with Alpha instead.
    play = image('IMG_Play', 'audio_play', CENTER(84, 84, m=(10, 0, 0, 0)), color='COLOR_PURE_BLACK',
                 binding=bind_alpha(STATE, {v: 100 for v in PAUSED}, default=0))
    return panel('PAN_PlayPause', [pause, play], CENTER())
def looks(name, choices, size=32):
    """Labels over each other, each shown for its STATE values: [(text, color, values)] (a chip's state)."""
    return panel('PAN_' + name, [label('TXT_%s%d' % (name, i), t, 'WIDGET_SUBHEADER_TEXT', CENTER(), color=c, size=size,
                                       binding=bind_alpha(STATE, {v: 100 for v in on}, default=0))
                                 for i, (t, c, on) in enumerate(choices)], CENTER())
def shuffle_look():            # "Shuffle", in the accent color while on
    return looks('Shuffle', [('Shuffle', WHITE, SHUF_OFF), ('Shuffle', ACCENT, SHUF_ON)])
CAR_TV = [v for v in range(256) if not v & 32]
CAR_BOTH = [v for v in range(256) if v & 32 and not v & 128]
CAR_PAD = [v for v in range(256) if v & 32 and v & 128]
@app.screen
def screen():
    """Art (the album cover; the station's icon with pocket radio on a game station), title, artist, progress, the
    transport, a status line (TEXT(2) on this page: where it plays and through what), the quick switches, volume."""
    A = 400   # album art size
    art = panel('PAN_Art', [rect('RECT_ArtBg', color=CARD, radius=24), image('IMG_Art', ART, CENTER(A, A))], LP(A, A, ha='HALIGN_CENTER', m=(0, 16, 0, 0)))
    title = label('TXT_Title', ' ', 'WIDGET_HEADER_TEXT', LP(600, ha='HALIGN_CENTER', m=(0, 20, 0, 0)), color=WHITE,
                  behaviors=[marquee()], halign='CENTER', binding=bind_text(TEXT(0)))
    artist = label('TXT_Artist', ' ', 'WIDGET_SUBHEADER_TEXT', LP(600, ha='HALIGN_CENTER'), color=MED,
                   behaviors=[marquee()], halign='CENTER', binding=bind_text(TEXT(1)))
    progress = meter('METER_Progress', 600, binding=bind_meter(INT(0), INT(1)))
    times = panel('PAN_Times', [
        label('TXT_Elapsed', ' ', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT'), color=MUTED, size=40, binding=bind('RawText', INT(0), time=True)),
        label('TXT_Remaining', ' ', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_RIGHT'), color=MUTED, size=40, binding=bind('RawText', INT(1), time=True))],
        LP(600, ha='HALIGN_CENTER'))
    transport = stack('STACK_Transport', [button('FF_PREV', 'Prev', 160, 160, content=skip_glyph(True)),
                                          button('FF_PLAYPAUSE', ' ', 200, 200, bg=ACCENT, content=playpause()),
                                          button('FF_NEXT', 'Next', 160, 160, content=skip_glyph(False))],
                      LP(ha='HALIGN_CENTER', m=(0, 8, 0, 0)), horizontal=True, padding=48, behaviors=[row_nav()])
    status = label('TXT_Status', ' ', 'WIDGET_SUBHEADER_TEXT', LP(700, ha='HALIGN_CENTER', m=(0, 4, 0, 0)), color=MUTED, size=30,
                   behaviors=[marquee()], halign='CENTER', binding=bind_text(TEXT(2)))
    # volume of the radio on foot (TV / controller; in the car the game's radio volume applies): TEXT(4) on this page
    vol = stepper('Volume', 'FF_VOL', 'Volume', binding=bind_text(TEXT(4)), w=640, h=80, vw=200)
    shuf = stack('STACK_Shuffle', [button('FF_SHUFFLE', 'Shuffle', 240, 80, content=shuffle_look())], LP(ha='HALIGN_CENTER'),
                 horizontal=True, behaviors=[row_nav()])
    # volume: a column of its own with nav(None), as Settings' rows (a bare stepper next to row_nav() rows was skipped
    # by Down; inside one nav(None) column with them, too)
    volc = stack('STACK_Vol', [vol], LP(ha='HALIGN_CENTER'), padding=0, behaviors=[nav(None)])
    return stack('STACK_Player', [art, title, artist, progress, times, status, transport, shuf, volc], LP(), padding=10)

def switch_row(name, text, ev, on):
    """A row with an on/off switch (shown for the STATE values in on). Cross or Left / Right flip it (ev)."""
    sw = switch('Sw', lambda: bind_alpha(STATE, {v: 100 for v in on}, default=0))
    look = [rect('RECT_RowHi', color=CARD, radius=16, lp=FILL(), binding=focus_binding()),
            label('TXT_' + name, text, 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', va='VALIGN_CENTER', m=(24, 0, 0, 0)), color=WHITE, size=34),
            sw]
    return panel('BTN_' + name, look, LP(640, 80, ha='HALIGN_CENTER'), [focusable(), selectable(event(ev)), adjustable(ev)])

def car_row():
    """In a vehicle: TV, TV + Controller or Controller, a < > stepper like On foot; the value is three labels over each
    other shown by STATE bits 5 and 7 (no text slot left), drawn inside the stepper (extra=) so it stays the column's
    own focusable row (a panel around it was skipped by Up / Down)."""
    choices = [('Tv', 'TV', [v for v in range(256) if not v & 32]),
               ('Both', 'TV + Controller', [v for v in range(256) if v & 32 and not v & 128]),
               ('Pad', 'Controller', [v for v in range(256) if v & 32 and v & 128])]
    labels = [label('TXT_CarOut%s' % name, t, 'WIDGET_SUBHEADER_TEXT', LP(300, ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, 76, 0)),
                    color=WHITE, size=34, halign='CENTER', binding=bind_alpha(STATE, {v: 100 for v in on}, default=0))
              for name, t, on in choices]   # in the value box of stepper(): vw 300, right margin 20 + 56
    return stepper('CarOut', 'FF_PADCAR', 'In a vehicle', text=' ', vw=300, minus='\u2039', plus='\u203a', extra=labels)

def speaker_settings():
    """The radio away from the car stereo (the speaker service in the radio payload): on foot through the TV and / or
    the controller speaker; a copy on the controller in the car; the controller's Bluetooth lag."""
    rows = [stepper('FootOut', 'FF_FOOTOUT', 'On foot', binding=bind_text(TEXT(5)), vw=300, minus='\u2039', plus='\u203a'),
            # Off / TV / Controller / TV + Controller (one row: the app has 32 events)
            car_row(),   # TV / TV + Controller / Controller (the TV silent)
            # the controller waits 0..500 ms for the TV (a TV on Bluetooth speakers is late): - / + and a bar (INT(0) of
            # INT(1) while this page is on screen; they are the track time elsewhere); app.c speeds up a held direction
            slider('Delay', 'FF_SYNC', 'Controller delay', INT(0), INT(1), binding=bind_text(TEXT(4)),
                   hint='Tap for 1 ms \u00b7 hold to go faster')]   # volume: VI-Patch's Radio Volume row (the radio reads it)
    return stack('STACK_Speaker', rows, LP(ha='HALIGN_CENTER', m=(0, 8, 0, 0)), padding=8, behaviors=[nav(None)])

def settings():
    """The switches: Triangle on the phone's home screen opens FruityFish (its prompt says so); the home screen widget
    (the card) shown. They sit in a navigable column of their own: a bare focusable between the player's navigable
    rows was skipped (Down from Shuffle went straight to the tabs)."""
    rows = [switch_row('Triangle', 'Triangle opens FruityFish', 'FF_TRIANGLE', TRI_ON),
            switch_row('Widget', 'Home screen widget', 'FF_WIDGET', WIDGET_ON)]
    return stack('STACK_Settings', rows, LP(ha='HALIGN_CENTER', m=(0, 8, 0, 0)), padding=8, behaviors=[nav(None)])

def track_list(library, paging=True):
    """ROWS focusable two-line rows over one multi-line label (TEXT(2)). Cross on a row posts FF_ROW<i> (play it); in
    the Library, Right goes to its + (FF_ADD<i>: add it to the queue). Under the list: the range line, then paging."""
    p = app.current_page; rows = []; rw = W - (ROW_H + 16 if library else 0)
    for i in range(ROWS):
        hi = rect('RECT_RowHi', color=CARD, radius=16, lp=FILL(), binding=focus_binding())
        rowb = panel('BTN_Row_%d_%d' % (p, i), [hi], LP(rw, ROW_H), [focusable(), selectable(event('FF_ROW%d' % i))])
        if library:
            add = panel('BTN_Add_%d_%d' % (p, i), [rect('RECT_AddBg', color=CARD, radius=ROW_H // 2, lp=CENTER(72, 72)),
                                                  rect('RECT_AddHi', color=ACCENT, radius=ROW_H // 2, lp=CENTER(72, 72), binding=focus_binding()),
                                                  label('TXT_Add', '+', 'WIDGET_HEADER_TEXT', CENTER(), color=WHITE, size=48)],
                        LP(ROW_H, ROW_H), [focusable(), selectable(event('FF_ADD%d' % i))])
            rows.append(stack('STACK_Row%d' % i, [rowb, add], LP(W, ROW_H), horizontal=True, padding=16, behaviors=[row_nav()]))
        else:
            rows.append(rowb)
    focus_col = stack('STACK_Rows', rows, LP(W, ROW_H * ROWS, va='VALIGN_TOP'), padding=0, behaviors=[nav(None)])
    def text(name, color, t): return label(name, ' ', 'WIDGET_SUBHEADER_TEXT', LP(rw - 56, ha='HALIGN_LEFT', va='VALIGN_TOP', m=(28, 0, 0, 0)),
                                           color=color, size=LIST_PT, halign='LEFT', binding=bind_text(TEXT(t)))
    lst = panel('PAN_List', [focus_col, text('TXT_List', WHITE, 2), text('TXT_ListArtists', MUTED, 3)], LP(W, ROW_H * ROWS + 2 * LINE, ha='HALIGN_CENTER'))
    # one row for paging: < Page >, a tap = a page, held = 100 tracks at a time (app.c, phone_repeat)
    if not paging: return lst
    pg = [stepper('Page', 'FF_PAGE', text='Page', w=320, h=88, minus='\u2039', plus='\u203a')]
    paging = stack('STACK_Paging', pg, LP(ha='HALIGN_CENTER'), horizontal=True, padding=16, behaviors=[row_nav()])
    return stack('STACK_ListPage', [lst, paging], LP(), padding=8)

def now_row():
    """Up Next's top: the playing track as a row (cover, title, artist), like the rows under it but larger."""
    A = 128
    art = panel('PAN_NowArt', [rect('RECT_NowArtBg', color=CARD, radius=12), image('IMG_NowArt', ART, CENTER(A, A))], LP(A, A, va='VALIGN_CENTER'))
    txt = stack('STACK_NowText', [
        label('TXT_NowTitle', ' ', 'WIDGET_HEADER_TEXT', LP(W - A - 24), color=WHITE, size=44, behaviors=[marquee()], binding=bind_text(TEXT(0))),
        label('TXT_NowArtist', ' ', 'WIDGET_SUBHEADER_TEXT', LP(W - A - 24), color=MED, size=36, behaviors=[marquee()], binding=bind_text(TEXT(1)))],
        LP(W - A - 24, va='VALIGN_CENTER'), padding=0)
    return stack('STACK_NowRow', [art, txt], LP(W, A, ha='HALIGN_CENTER', m=(0, 16, 0, 0)), horizontal=True, padding=24)

def heading(text_):
    return panel('PAN_Heading', [label('TXT_Heading', text_, 'WIDGET_HEADER_TEXT', LP(ha='HALIGN_LEFT', m=(28, 0, 0, 0)), color=WHITE, size=40)],
                 LP(W, ha='HALIGN_CENTER', m=(0, 20, 0, 4)))   # left, in line with the rows' text

def info(name, lines):
    """Plain text lines under a heading."""
    return [heading(name)] + [label('TXT_Info', t, 'WIDGET_SUBHEADER_TEXT', LP(W - 56, ha='HALIGN_CENTER'), color=MED, size=32) for t in lines]

@app.page(SETTINGS)
def settings_page():
    return stack('STACK_SettingsPage', [heading('Where the music plays'), speaker_settings(), heading('App'), settings()]
                 + [heading('Music'), sources_row()], LP(m=(0, 16, 0, 0)), padding=8)

def sources_row():
    """Settings' way to the Sources page: a row with what each source has (TEXT(2) on this page: app.c from "src"), >."""
    look = [rect('RECT_RowHi', color=CARD, radius=16, lp=FILL(), binding=focus_binding()),
            label('TXT_Sources', 'Music sources', 'WIDGET_SUBHEADER_TEXT', LP(ha='HALIGN_LEFT', m=(24, 14, 0, 0)), color=WHITE, size=34),
            label('TXT_SourcesSub', ' ', 'WIDGET_SUBHEADER_TEXT', LP(560, ha='HALIGN_LEFT', va='VALIGN_BOTTOM', m=(24, 0, 0, 14)), color=MED, size=28,
                  behaviors=[marquee()], binding=bind_text(TEXT(2))),
            label('TXT_SourcesGo', '\u203a', 'WIDGET_HEADER_TEXT', LP(ha='HALIGN_RIGHT', va='VALIGN_CENTER', m=(0, 0, 28, 0)), color=MED, size=48)]
    row = panel('BTN_Sources', look, LP(640, 120, ha='HALIGN_CENTER'), page_link(SOURCES, SETTINGS))
    return stack('STACK_SourcesRow', [row], LP(ha='HALIGN_CENTER'), padding=0, behaviors=[nav(None)])

@app.page(SOURCES)
def sources_page():
    """The sources (the radio's "src"): a row each, its name and in grey On / Off and its status; Cross turns it on or
    off (the radio loads the library again). Sign in opens the radio's sources page in the PS5 browser (Jellyfin's
    sign-in, Plex's plex.tv/link code). (New files: the Library's Refresh. 32 events at most: Refresh's event.)"""
    btns = stack('STACK_SourceBtns', [button('FF_REFRESH', 'Sign in & manage', 420, 80, size=34)],
                 LP(ha='HALIGN_CENTER'), horizontal=True, padding=24, behaviors=[row_nav()])
    return stack('STACK_SourcesPage', [heading('Music sources'), track_list(False, paging=False), btns]
                 + info('', ['Sign in opens the PS5 browser.', 'PS button to come back.']), LP(m=(0, 8, 0, 0)), padding=8)

@app.page(1)
def up_next():
    return stack('STACK_UpNext', [now_row(), heading('Next up'), track_list(False)], LP(), padding=8)

@app.page(2)
def library():
    """The view (Songs / Albums / Artists: TEXT(4) on this page) on a < > row over the list; inside an artist or an
    album the list's first row goes back. Refresh: the radio loads its sources again."""
    view = stack('STACK_View', [stepper('View', 'FF_MODE', 'Show', binding=bind_text(TEXT(4)), w=640, h=80, vw=300, minus='\u2039', plus='\u203a')],
                 LP(ha='HALIGN_CENTER'), padding=0, behaviors=[nav(None)])
    refresh = stack('STACK_Refresh', [button('FF_REFRESH', 'Refresh library', 340, 80, size=34)], LP(ha='HALIGN_CENTER'),
                    horizontal=True, behaviors=[row_nav()])
    return stack('STACK_Library', [view, track_list(True), refresh], LP(m=(0, 8, 0, 0)), padding=8)

@app.page(3)
def radio_page():
    """The game's radio stations (the wheel's, in its order). Cross tunes the vehicle's radio (app.c: "tune <i>").
    The same rows as the lists: station names in TEXT(2), "Playing" / the result in TEXT(3)."""
    return stack('STACK_Radio', [heading('Game radio'), track_list(False)], LP(), padding=8)

if __name__ == '__main__':
    app.main()
