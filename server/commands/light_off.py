from urllib.parse import quote
from urllib.request import urlopen

import appsettings

DESCRIPTION = 'Turns the robot\'s night lamp off: its screen goes back to normal.'


def run():
    host = getattr(appsettings, 'ROBOT_HOST', '192.168.1.110')
    with urlopen(f'http://{host}/command?cmd=' + quote('lamp off'), timeout=8) as response:
        reply = response.read().decode()
    if 'LAMP off' not in reply:
        raise RuntimeError('lamp command failed')
    return 'Light off.'
