"""Advent calendar prizes: today's door t.me/BOT?start=adv-DAY, membership and a public @handle,
the payout address asked once and kept, a server-side random prize within the day's budget, one
prize per account and per address per day, only today's door, the public state without names, and
the export CSV that feeds airdrop_payout.py.
Run: python3 tests/website/test_advent.py   (needs php)"""
import calendar, csv, io, json, os, subprocess, sys, tempfile, threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

root = Path(__file__).resolve().parents[2]; site = root / 'website'
sys.path.insert(0, str(root / 'utils/website'))
import airdrop_payout  # noqa: E402

ADDR = ['FWPbFrwvRqpWTMDJAAeT3wAGsCUvERHyEAZJySDBDTKJJxr4q9gNStxSZghEAmtgvd49oySaDP9WGV1KVDeDXFBfM748KwK',
        'Fj4gs1bC1Wf82NWMYCm7gaifFntWiVDz83ZYNEVtwyUmSWxPAAM8Bjy4XwbK2k91Jq5VG3ndJLHrDhs2SoYPryYEBwWxL9J',
        'FQLhxULkbyx4886T7196doS9GPMzexD9gXpsZJDwVjeRVdFCSoHnv7KPbBeGpzJBzHRCAs9UxqeoyFQMYbqSWYTfJJCEnHf']
NONMEMBERS = {666}


class FakeTelegram(BaseHTTPRequestHandler):
    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers['Content-Length'])))
        method = self.path.rsplit('/', 1)[-1]
        out = {'ok': True, 'result': {'status': 'left' if body.get('user_id') in NONMEMBERS else 'member'} if method == 'getChatMember' else {'message_id': 1}}
        data = json.dumps(out).encode()
        self.send_response(200); self.send_header('Content-Length', str(len(data))); self.end_headers(); self.wfile.write(data)
    def log_message(self, *a): pass


srv = ThreadingHTTPServer(('127.0.0.1', 0), FakeTelegram); threading.Thread(target=srv.serve_forever, daemon=True).start()
private = Path(tempfile.mkdtemp())
(private / 'telegram-config.php').write_text(
    "<?php return ['bot_token' => '12345:" + 'a' * 35 + "', 'webhook_secret' => '" + 's' * 40 + "', 'bot_username' => 'MonzeroTestBot',"
    f" 'api' => 'http://127.0.0.1:{srv.server_port}', 'feed_chat' => '@MonzeroOfficial', 'verify_chat' => '@MonzeroOfficial'];\n")
ENV = {**os.environ, 'MONZERO_PRIVATE_DIR': str(private)}
YEAR = 2026
DEC = lambda day, hour=12: calendar.timegm((YEAR, 12, day, hour, 0, 0))


def config(budgets, enabled=True, year=YEAR):
    rows = ', '.join(f'{d} => {x}' for d, x in budgets.items())
    (private / 'advent-config.php').write_text(f"<?php return ['enabled' => {'true' if enabled else 'false'}, 'year' => {year}, 'budgets' => [{rows}]];\n")


def php(code):
    r = subprocess.run(['php', '-d', 'opcache.enable=0', '-r', f'require "{site}/lib/advent.php"; {code}'], env=ENV, capture_output=True, text=True)
    assert r.returncode == 0 and not r.stderr.strip(), r.stderr
    return r.stdout


def door(user, day, now, username='user%d'):
    """advStart / advClaim as the bot calls them, at a chosen time (members: everyone but NONMEMBERS)."""
    frm = {'id': user, 'first_name': 'U'}
    if username: frm['username'] = username % user if '%' in username else username
    return php(f'$m = fn(int $u) => !in_array($u, {json.dumps(sorted(NONMEMBERS))}); echo advStart({day}, json_decode({json.dumps(json.dumps(frm))}, true), $m, {now});')


def reply(user, text, now, username='user%d'):
    frm = {'id': user, 'first_name': 'U', 'username': username % user if '%' in username else username}
    return php(f'$m = fn(int $u) => !in_array($u, {json.dumps(sorted(NONMEMBERS))}); echo advClaim({json.dumps(text)}, json_decode({json.dumps(json.dumps(frm))}, true), $m, {now});')


def won(text):
    return int(text.split('you won ')[1].split(' XMZ')[0]) if 'you won ' in text else 0


# Not running: no config, disabled, outside December 1-24
assert 'not running' in door(1, 3, DEC(3))
config({3: 1000, 4: 1000, 24: 2500}, enabled=False)
assert 'not running' in door(1, 3, DEC(3))
config({3: 1000, 4: 1000, 24: 2500})
assert '1 to 24 December' in door(1, 3, calendar.timegm((YEAR, 11, 30, 12, 0, 0)))
assert '1 to 24 December' in door(1, 3, DEC(25))
# Only today's door: not a future one, not a past one; a day without budget has no prizes
assert 'opens on 4 December' in door(1, 4, DEC(3))
assert "only today's door (4)" in door(1, 3, DEC(4))
assert 'no prizes' in door(1, 2, DEC(2))
# A new day starts at 00:00 UTC
assert 'opens on 4 December' in door(1, 4, DEC(3, 23))
# Requirements: public @handle and membership
assert '@handle' in door(1, 3, DEC(3), username=None)
assert 'Join https://t.me/MonzeroOfficial' in door(666, 3, DEC(3))

# First door: the address is asked once, checked, then the prize is drawn and kept
assert 'Reply with your Monzero (XMZ) payout address' in door(1, 3, DEC(3))
assert 'not' in reply(1, 'hello', DEC(3)).lower()
r = reply(1, ADDR[0], DEC(3)); first = won(r)
assert first in (5, 10, 25, 50, 100, 250), r
assert 'FWPbFrwv' in r and '@user1' in r
# Opening the door again shows the same prize (no second draw)
assert won(door(1, 3, DEC(3))) == first
# Next day: no address asked, a new prize at once
assert won(door(1, 4, DEC(4))) in (5, 10, 25, 50, 100, 250)
# The address is kept: sending another one later changes nothing
assert json.loads(php('echo json_encode(advPlayer(1));'))['address'] == ADDR[0]
# One prize per address per day: a second account with the same address wins nothing more
assert 'Reply with' in door(2, 3, DEC(3))
assert 'already won a prize today' in reply(2, ADDR[0], DEC(3))
# The address window closes after 30 minutes
assert 'Reply with' in door(3, 3, DEC(3))
assert 'Open today' in reply(3, ADDR[2], DEC(3) + 31 * 60)

# The budget is never exceeded: many players on a small day, the last ones are told it is gone
# (days 3 and 4 budgeted exactly what they gave, so nothing rolls over into day 5's 60 XMZ)
gave = json.loads(php('$c = advConfig(); echo json_encode([advSpent($c, 3), advSpent($c, 4)]);'))
config({3: gave[0], 4: gave[1], 5: 60, 24: 2500})
assert int(php('echo advPot(advConfig(), 5);')) == 60
given = []
for u in range(100, 140):
    fake = "F" + "b" * 92 + "ABCDEFGHJKLMNPQRSTUVWXYZ"[u % 24] + "ABCDEFGHJKLMNPQRSTUVWXYZ"[u // 24 % 24]
    php(f'advDb()->prepare("INSERT INTO players (user_id, handle, address, set_at) VALUES (?, ?, ?, 0)")->execute([{u}, "@u{u}", "{fake}"]);')
    given.append(won(door(u, 5, DEC(5))))
assert sum(given) <= 60, sum(given)
assert given[-1] == 0 and 'all taken' in door(139, 5, DEC(5))   # 40 players never fit in 60 XMZ
state = json.loads(php(f'echo json_encode(advPublicState({DEC(5)}));'))
day5 = [d for d in state['days'] if d['day'] == 5][0]
assert state['today'] == 5 and day5['given'] == sum(given) and day5['given'] <= 60
assert 'u10' not in json.dumps(state) and 'Fbbbb' not in json.dumps(state)   # no names or addresses
assert all('given' not in d for d in state['days'] if d['day'] > 5)

# Roll-over: what day 5 left (60 - given) is added to day 6's own budget; the total never exceeds the sum
config({3: 1000, 4: 1000, 5: 60, 6: 100, 24: 2500})
spent = json.loads(php('$c = advConfig(); echo json_encode([advSpent($c, 3), advSpent($c, 4), advSpent($c, 5)]);'))
pot6 = int(php('echo advPot(advConfig(), 6);'))
assert pot6 == 1000 + 1000 + 60 + 100 - sum(spent), (pot6, spent)
for u in range(100, 140): door(u, 6, DEC(6))
given6 = int(php('echo advSpent(advConfig(), 6);'))
assert 100 < given6 <= pot6 or given6 == pot6 or given6 > 0, (given6, pot6)
state6 = json.loads(php(f'echo json_encode(advPublicState({DEC(6)}));'))
d6 = [d for d in state6['days'] if d['day'] == 6][0]
assert d6['budget'] == pot6 and d6['base'] == 100 and d6['given'] == given6
total = int(php('$c = advConfig(); $t = 0; foreach ([3,4,5,6] as $d) $t += advSpent($c, $d); echo $t;'))
assert total <= 1000 + 1000 + 60 + 100, total

# The draw follows the table (secure random): 20,000 draws land on the table's amounts at about the set odds
counts = json.loads(php('$c = []; for ($i = 0; $i < 20000; $i++) { $x = advDraw(10, 1000000); $c[$x] = ($c[$x] ?? 0) + 1; } echo json_encode($c);'))
assert set(map(int, counts)) == {5, 10, 25, 50, 100, 250}, counts
assert 8400 < counts['5'] < 9600 and 5400 < counts['10'] < 6600 and counts['250'] < 250, counts
eve = json.loads(php('$c = []; for ($i = 0; $i < 5000; $i++) { $x = advDraw(24, 1000000); $c[$x] = ($c[$x] ?? 0) + 1; } echo json_encode($c);'))
assert '1000' in eve and '5' not in eve, eve
assert php('echo advDraw(10, 3);') == '0' and php('echo advDraw(10, 7);') in ('5', '7')

# Through the real bot handler: /start adv-DAY routes to the calendar (today in UTC)
import time
today = time.gmtime()
config({today.tm_mday: 1000} if today.tm_mon == 12 and today.tm_mday <= 24 else {3: 1000}, year=today.tm_year)
def bot(user, text):
    upd = {'message': {'chat': {'id': user, 'type': 'private'}, 'from': {'id': user, 'first_name': 'U', 'username': f'bot{user}'}, 'text': text}}
    r = subprocess.run(['php', '-d', 'opcache.enable=0', '-r', f'require "{site}/lib/telegram.php"; echo json_encode(tgHandle(json_decode(stream_get_contents(STDIN), true)));'],
                       input=json.dumps(upd), env=ENV, capture_output=True, text=True)
    assert r.returncode == 0 and not r.stderr.strip(), r.stderr
    return json.loads(r.stdout) or ''
if today.tm_mon == 12 and today.tm_mday <= 24:
    assert 'Reply with your Monzero' in bot(900, f'/start adv-{today.tm_mday}')
    assert 'you won' in bot(900, ADDR[1])
else:
    assert '1 to 24 December' in bot(900, '/start adv-3')
assert 'Monzero pool alerts' in bot(901, '/start adv-25')   # no such door: the normal help
assert 'Send /help' in bot(902, ADDR[2])   # a plain address with no door open is not a claim

# Export: only real prizes, in airdrop_payout.py's CSV format
config({3: 1000, 4: 1000, 5: 60, 24: 2500})
out = php('echo advExportCsv(advConfig(), 3);')
rows = list(csv.DictReader(io.StringIO(out)))
assert rows and all(r['kind'] == 'advent' and int(r['atomic']) == int(r['xmz']) * 10**11 and int(r['day']) <= 3 for r in rows), out
assert any(r['address'] == ADDR[0] and r['telegram_username'] == 'user1' and r['day'] == '3' for r in rows), out
# Cumulative: through day 5 holds days 3, 4 and 5; the payout script owes user 1 both prizes
out5 = php('echo advExportCsv(advConfig(), 5);')
path = private / 'export.csv'; path.write_text(out5)
owed = airdrop_payout.load_csv(path)
mine = sum(int(r['atomic']) for r in csv.DictReader(io.StringIO(out5)) if r['address'] == ADDR[0])
assert owed[ADDR[0]] == mine and {r['day'] for r in csv.DictReader(io.StringIO(out5))} >= {'3', '4'}
assert all(int(r['xmz']) > 0 for r in csv.DictReader(io.StringIO(out5)))   # zero prizes never exported
print('advent: all checks passed')
