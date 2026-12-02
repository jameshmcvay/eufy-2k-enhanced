"""Human confirmations; camera identity checks belong to the operation itself."""
import json
from common import require

def camera_name(target, name=None):
    serial=target.get('station_sn','')
    model=serial[:6] if serial else target.get('model')
    require(model in ('T8400P','T8410P'),'Cannot confirm an unidentified camera.')
    label='Pan/Tilt camera' if model=='T8410P' else 'Fixed camera'
    if name:
        label+=' '+json.dumps(name,ensure_ascii=False)
    elif serial:
        label+=' (…'+serial[-4:]+')'
    return label

def confirm(question):
    import guide
    if guide.active() and not question.startswith(guide.PAD):question=guide.PAD+question
    try:answer=input(question+' [y/N] ')
    except EOFError:return False
    return answer.strip().lower() in ('y','yes')

def confirm_camera(action,target,name=None):
    require(action in ('Install firmware on','Update','Restore stock firmware on'),'Unsupported confirmation action.')
    return confirm(action+' '+camera_name(target,name)+' now?')
