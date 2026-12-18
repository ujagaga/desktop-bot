from urllib.parse import quote
from urllib.request import urlopen

import appsettings

DESCRIPTION = 'Turns the robot\'s night lamp on: its screen glows white at full brightness.'


def run():
    host = getattr(appsettings, 'ROBOT_HOST', '192.168.1.110')
    with urlopen(f'http://{host}/command?cmd=' + quote('lamp on'), timeout=8) as response:
        reply = response.read().decode()
    if 'LAMP on' not in reply:
        raise RuntimeError('lamp command failed')
    return 'Light on.'
