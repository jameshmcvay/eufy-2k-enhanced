"""Installer output. In a terminal: one quiet page per step, a single live status line,
▸ only when you need to act, and Ctrl-T for the full detail. Otherwise numbered sections.

Stages started by the wizard send their lines here too: shown in detail mode, always
kept in the session log."""
import json
import os
import re
import shutil
import signal
import sys

TITLES = ('Check this Mac', 'Sign in', 'Build the firmware', 'Check the camera', 'Install',
          'Start streaming', 'Finish')
TOTAL = len(TITLES)
PAD = '  '
NAME = 'Eufy 2K Enhanced'
_page = {'current': 0, 'camera': None, 'status': False, 'blank': True}
_action = {}
ANSI = re.compile(r'\033\[[0-9;?]*[A-Za-z]|\r')


def active():
    return os.environ.get('EUFY_GUIDE') == '1'


def pages():
    """Quiet pages only for a person at a terminal; EUFY_PAGES=0 scrolls instead."""
    return active() and sys.__stdout__.isatty() and os.environ.get('EUFY_PAGES') != '0'


def detailed():
    flag = os.environ.get('EUFY_DETAIL_FLAG')
    return not pages() or bool(flag and os.path.exists(flag))


def quiet():
    """A person at a terminal with details off: progress goes on the live line."""
    return pages() and not detailed()


def log(text):
    path = os.environ.get('EUFY_LOG')
    if path:
        try:
            with open(path, 'a', encoding='utf-8') as f:
                f.write(ANSI.sub('', text))
        except OSError:
            pass


def _action_file():
    flag = os.environ.get('EUFY_DETAIL_FLAG')
    return os.path.join(os.path.dirname(flag), 'action') if flag else None


def _remember(text, up, manual=False):
    """A ▸ line `up` rows above the cursor, to dim once it is done. Kept beside the
    detail flag, since a stage prints the line and the wizard often prints next."""
    if not pages():
        return
    data = {'text': text, 'up': up, 'manual': manual}
    path = _action_file()
    try:
        if path:
            with open(path, 'w') as f:
                json.dump(data, f)
            return
    except OSError:
        pass
    _action.clear()
    _action.update(data)


def _forget():
    path = _action_file()
    data = None
    if path and os.path.exists(path):
        try:
            with open(path) as f:
                data = json.load(f)
        except (OSError, ValueError):
            pass
    elif _action:
        data = dict(_action)
    return data


def _drop():
    _action.clear()
    path = _action_file()
    if path:
        try:
            os.unlink(path)
        except OSError:
            pass


def aside(text):
    """A line that does not end a pending ▸ action (Ctrl-T's notice): the ▸ line moves up one."""
    _end_status()
    sys.__stdout__.write(PAD + _style('2', text) + '\n')
    sys.__stdout__.flush()
    data = _forget()
    if data:
        _remember(data['text'], data['up'] + 1, data.get('manual', False))


def settle(extra=0, manual=False):
    """Dim the last ▸ line. `extra` rows were written below it since it was remembered."""
    data = _forget()
    if not data or (data.get('manual') and not manual):
        return
    _drop()
    if not pages() or len(data['text']) >= shutil.get_terminal_size((80, 24)).columns:
        return
    up = data['up'] + extra
    sys.__stdout__.write(f'\r\033[K\033[{up}A\r\033[K' + _style('2', data['text']) + f'\033[{up}B\r')
    sys.__stdout__.flush()
    _page['status'] = False


def _out(text):
    """Pages go straight to the terminal, past a stage's filter; otherwise ordinary output."""
    settle()
    log(text)
    stream = sys.__stdout__ if pages() else sys.stdout
    stream.write(text)
    stream.flush()
    if text:
        _page['blank'] = text.endswith('\n\n') or text == '\n'


def _style(code, text):
    return f'\033[{code}m{text}\033[0m' if pages() else text


def _end_status():
    """Clear a live line, ours or one a stage left behind."""
    if pages():
        sys.__stdout__.write('\r\033[K')
    _page['status'] = False


def camera(label):
    _page['camera'] = label


def intro(lines, prompt=True):
    if pages():
        sys.__stdout__.write('\033[H\033[2J')
    _out('\n' + '\n'.join(lines) + '\n')
    if pages() and prompt:
        try:
            input('\n' + _style('2', 'Press Enter to start.' + (' Ctrl-T shows details at any time.' if hasattr(signal, 'SIGINFO') else '')) + ' ')
        except EOFError:
            pass


def section(number, about=''):
    """Start step `number`: a fresh page in a terminal, a numbered heading otherwise."""
    _page['current'] = number
    title = TITLES[number - 1]
    if pages():
        _end_status()
        _drop()
        sys.__stdout__.write('\033[H\033[2J')
        who = (' · ' + _page['camera']) if _page['camera'] else ''
        _out('\n' + _style('2', NAME + who) + '\n\n' + _style('1', f'{number}/{TOTAL}  {title}') + '\n')
        if about:
            _out(_style('2', about) + '\n')
        _out('\n')
    else:
        head = f'{number}/{TOTAL}  {title} '
        _out('\n' + head + '─' * max(4, min(72, shutil.get_terminal_size((72, 20)).columns) - len(head)) + '\n')
        if about:
            _out(PAD + about + '\n')
        _out('\n')


def status(text):
    """A live line that the next status, ✓ or ▸ replaces; a normal line in detail mode."""
    if detailed():
        _out(PAD + '· ' + text + '\n')
        return
    settle()
    log(PAD + '· ' + text + '\n')
    sys.__stdout__.write('\r\033[K' + PAD + text)
    sys.__stdout__.flush()
    _page['status'] = True


step = status


def done(text):
    _end_status()
    _out(PAD + '✓ ' + text + '\n')


def action(text):
    _end_status()
    _out(('' if _page['blank'] else '\n') + PAD + _style('1', '▸ ' + text) + '\n\n')
    # Followed by a prompt the person answers; the caller dims it with settle(manual=True).
    _remember(PAD + '▸ ' + text, 2, manual=True)


def note(text):
    _end_status()
    _out(''.join(((PAD + line) if line else '') + '\n' for line in text.splitlines()))


def detail(text):
    """Only in detail mode; always in the log."""
    if detailed():
        note(text)
    else:
        log(''.join(PAD + line + '\n' for line in text.splitlines()))


def failure(message):
    """Where the installer stopped and how to go on. Returns True when it showed the message."""
    _end_status()
    number = _page['current']
    where = f'Stopped at {number}/{TOTAL} {TITLES[number - 1]}' if number else 'Stopped before the first step'
    _out('\n' + PAD + '✗ ' + where + '\n' + ''.join(((PAD + line) if line else '') + '\n' for line in message.splitlines()))
    return pages()


def say(text, plain=None):
    """A stage message: its guided wording when guided, the original otherwise."""
    if not active():
        print(text, flush=True)
    else:
        print(plain if plain is not None else text, flush=True)


class Stage:
    """Stage output while guided: indented, logged, and in quiet mode only actions, errors and prompts."""

    def __init__(self, stream):
        self.stream = stream
        self.pending = ''

    def _keep(self, line):
        body = line.strip()
        return detailed() or body.startswith(('▸', '✗')) or body.lower().startswith(('error', 'stopped'))

    def write(self, text):
        self.pending += text
        while '\n' in self.pending:
            line, self.pending = self.pending.split('\n', 1)
            shown = line if line.startswith(PAD) or not line.strip() else PAD + line.lstrip()
            log(shown + '\n')
            if not detailed() and line.strip().startswith('·'):
                status(line.strip()[1:].strip())
            elif self._keep(line):
                settle()
                _end_status()
                acting = line.strip().startswith('▸')
                self.stream.write((_style('1', shown) if acting else shown) + '\n')
                _page['blank'] = not shown.strip()
                if acting:
                    self.stream.flush()
                    _remember(shown, 1)
        if self.pending and self.pending.rstrip().endswith((':', '?', ']')):
            # An input() prompt: show it now. The terminal echoes the answer and the newline.
            settle()
            _end_status()
            self.stream.write(PAD + self.pending.lstrip())
            log(PAD + self.pending.lstrip() + '\n')
            self.pending = ''
        self.stream.flush()
        return len(text)

    def flush(self):
        self.stream.flush()

    def __getattr__(self, name):
        return getattr(self.stream, name)


Indent = Stage


def indent_stage_output():
    if active() and not isinstance(sys.stdout, Stage):
        sys.stdout = Stage(sys.stdout)
