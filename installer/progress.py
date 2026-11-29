"""Fixed, credential-free progress while a bounded operation is running."""
from contextlib import contextmanager
import sys
import threading
import time


@contextmanager
def elapsed_progress(seconds, *, interval=30, stream=None):
    output=sys.stderr if stream is None else stream
    stopped=threading.Event()
    started=time.monotonic()
    def report():
        while not stopped.wait(interval):
            elapsed=int(time.monotonic()-started)
            phase='waiting for final measurements' if elapsed>=seconds else 'measuring video and audio'
            print(f'RTSP check: {elapsed}/{seconds} seconds elapsed; {phase}…',file=output,flush=True)
    worker=threading.Thread(target=report,daemon=True)
    worker.start()
    try:
        yield
    finally:
        stopped.set()
        worker.join()
