"""Remove comment-only lines from shell scripts packed into the image.

The image has almost no free space. Comments are the one part of a script
that can go without changing what it does. A line is removed only when it
starts with '#' outside any quoted string or here-document; anything the
scanner is unsure about is kept.
"""
import re

HEREDOC=re.compile(r"<<-?\s*(['\"]?)([A-Za-z_][A-Za-z0-9_]*)\1")


def strip_comments(text):
    out=[];quote=None;heredoc=None
    for number,line in enumerate(text.split('\n')):
        body=line.strip()
        if heredoc is not None:
            out.append(line)
            if body==heredoc:heredoc=None
            continue
        if quote is None and body.startswith('#') and not (number==0 and body.startswith('#!')):
            continue
        out.append(line)
        i=0;pending=None
        while i<len(line):
            c=line[i]
            if quote=="'":
                if c=="'":quote=None
            elif quote=='"':
                if c=='\\':i+=1
                elif c=='"':quote=None
            elif c=='\\':i+=1
            elif c in '\'"':quote=c
            elif c=='#' and (i==0 or line[i-1] in ' \t;'):break
            elif c=='<' and pending is None:
                match=HEREDOC.match(line,i)
                if match:pending=match.group(2);i=match.end()-1
            i+=1
        if pending is not None and quote is None:heredoc=pending
    if quote is not None or heredoc is not None:raise ValueError('Unbalanced quoting; refusing to strip this script.')
    return '\n'.join(out)
