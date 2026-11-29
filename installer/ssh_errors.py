"""Classify transport failures using fixed messages, never raw remote output."""

import subprocess
from common import Stop


class SSHFailure(Stop):
    """Retryability applies only to explicitly read-only observations."""
    def __init__(self, message, *, retryable_read=False):
        super().__init__(message)
        self.retryable_read = retryable_read


def retryable_read(returncode, stderr):
    text = (stderr or b" ").decode("utf-8", errors="replace").lower()
    if returncode != 255 or any(s in text for s in (
            "host key verification failed", "remote host identification has changed",
            "permission denied", "no supported authentication methods")):
        return False
    return any(s in text for s in ("connection refused", "no route to host",
        "network is unreachable", "operation timed out", "connection timed out",
        "connection reset", "connection closed"))


def execute(args, *, timeout, input=None):
    # Never retry a command here: a lost reply may follow a completed mutation.
    # Keep CLI answers off SSH stdin and keep raw stderr out of diagnostics.
    try:
        result = subprocess.run(args, input=b"" if input is None else input,
                                capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        raise SSHFailure("Camera SSH timed out. Keep the saved session; resume verification rather than repeating an unconfirmed command.",
                         retryable_read=True) from None
    if result.returncode:
        raise SSHFailure(message(result.returncode, result.stderr),
                         retryable_read=retryable_read(result.returncode, result.stderr))
    return result.stdout


def message(returncode,stderr):
    text=(stderr or b'').decode('utf-8',errors='replace').lower()
    if returncode==255:
        if 'host key verification failed' in text or 'remote host identification has changed' in text:
            return 'Camera SSH identity could not be verified against the saved host key. Check the camera and recovery records; do not remove the host-key pin just to bypass this error.'
        if 'permission denied' in text or 'no supported authentication methods' in text:
            return 'The camera rejected the saved SSH key. Check that this camera is enrolled with its original recovery key.'
        if 'connection refused' in text:
            return 'The camera is not accepting SSH. If it is restarting, let startup finish; otherwise check its power and network address.'
        if any(s in text for s in ('no route to host','network is unreachable','operation timed out','connection timed out')):
            return 'The camera could not be reached. Check that this Mac is on the camera network and the saved address is current.'
        if 'connection reset' in text or 'connection closed' in text:
            return 'The camera closed the SSH connection. An in-progress command may be unconfirmed; resume the saved update if one was running.'
    return 'Camera command failed (exit '+str(returncode)+'). Check camera status before retrying; raw diagnostics are withheld.'
