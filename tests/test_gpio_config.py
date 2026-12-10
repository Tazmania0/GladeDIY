"""Validate pin configuration and compiled wiring, including PORT/SENSE routing."""
import importlib.util
from pathlib import Path
import re
import subprocess

import pytest

ROOT = Path(__file__).parents[1]
spec = importlib.util.spec_from_file_location('gpio_config', ROOT / 'scripts/gpio_config.py')
gpio_config = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gpio_config)


def preprocess(*defines):
    return subprocess.run(
        [str(ROOT / '.test-tools/ziglang/zig.exe'), 'cc', '-E', '-P', '-x', 'c',
         '-I' + str(ROOT), *['-D' + value for value in defines], '-'],
        input='#include "glade-pins.h"\ntrigger GLADE_TRIGGER_PORT GLADE_TRIGGER_PIN GLADE_TRIGGER_GPIO\n'
              'button GLADE_BUTTON_PORT GLADE_BUTTON_PIN GLADE_BUTTON_GPIO\n',
        capture_output=True, text=True,
    )


def test_default_pins_and_cross_port_override():
    result = preprocess()
    assert result.returncode == 0, result.stderr
    configured = dict(re.findall(r'^#define (GLADE_(?:TRIGGER|BUTTON)_(?:PORT|PIN)) (\S+)',
                                 (ROOT / 'glade-pins.h').read_text(), re.M))
    for signal in ('TRIGGER', 'BUTTON'):
        port = configured[f'GLADE_{signal}_PORT']
        pin = configured[f'GLADE_{signal}_PIN']
        assert f'{signal.lower()} {port} {pin} gpio{int(port, 0)}' in result.stdout
    result = preprocess('GLADE_TRIGGER_PORT=1', 'GLADE_TRIGGER_PIN=11',
                        'GLADE_BUTTON_PORT=0', 'GLADE_BUTTON_PIN=28')
    assert result.returncode == 0, result.stderr
    assert 'trigger 1 11 gpio1' in result.stdout and 'button 0 28 gpio0' in result.stdout
    result = preprocess('GLADE_TRIGGER_PORT=0', 'GLADE_TRIGGER_PIN=2',
                        'GLADE_BUTTON_PORT=1', 'GLADE_BUTTON_PIN=2')
    assert result.returncode == 0, result.stderr  # Same pin number on different ports is valid.
    assert 'button 1 2 gpio1' in result.stdout


@pytest.mark.parametrize('defines', [
    ['GLADE_TRIGGER_PORT=2'], ['GLADE_BUTTON_PORT=-1'],
    ['GLADE_TRIGGER_PIN=32'], ['GLADE_BUTTON_PIN=-1'],
    ['GLADE_TRIGGER_PORT=1', 'GLADE_TRIGGER_PIN=16'],
    ['GLADE_BUTTON_PORT=1', 'GLADE_BUTTON_PIN=16'],
    ['GLADE_TRIGGER_PORT=0', 'GLADE_TRIGGER_PIN=2',
     'GLADE_BUTTON_PORT=0', 'GLADE_BUTTON_PIN=2'],
    ['GLADE_TRIGGER_PORT=1', 'GLADE_TRIGGER_PIN=15',
     'GLADE_BUTTON_PORT=1', 'GLADE_BUTTON_PIN=15'],
])
def test_invalid_or_shared_gpio_is_rejected(defines):
    result = preprocess(*defines)
    assert result.returncode != 0 and 'error:' in result.stderr


def test_compiled_gpio_validation_and_wrong_mask_detection():
    dts = '''
gpio0: gpio@50000000 {
    status = "okay";
    phandle = < 0xe >;
};
gpio1: gpio@50000300 {
    status = "okay";
    phandle = < 0xf >;
    sense-edge-mask = < 0x8000 >;
};
gl_trigger: trigger {
    gpios = < &gpio0 0x1c 0x6 >;
};
gl_button: button {
    gpios = < &gpio1 0xf 0x11 >;
};
'''
    assert gpio_config.verify_gpio_wiring(dts) == ((0, 28), (1, 15))
    assert gpio_config.verify_gpio_wiring(dts.replace('&gpio0', '0xe').replace('&gpio1', '0xf')) == ((0, 28), (1, 15))
    with pytest.raises(AssertionError, match='PORT/SENSE'):
        gpio_config.verify_gpio_wiring(dts.replace('0x8000', '0x8'))
    with pytest.raises(AssertionError, match='electrical flags'):
        gpio_config.verify_gpio_wiring(dts.replace('0x6', '0x0'))
    bridge = dts.replace('0x1c 0x6', '0x2 0x0') + '''
gl_motor_in2: motor-in2 {
    gpios = < &gpio0 0x1c 0x0 >;
};
'''
    assert gpio_config.verify_gpio_wiring(bridge, bridge=True) == ((0, 2), (1, 15))
    with pytest.raises(AssertionError, match='share a GPIO port'):
        gpio_config.verify_gpio_wiring(bridge.replace('&gpio0 0x1c', '&gpio1 0xe'), bridge=True)


@pytest.mark.parametrize('defines', [
    ['GLADE_MOTOR_IN2_PORT=1'], ['GLADE_MOTOR_IN2_PIN=32'],
    ['GLADE_MOTOR_IN2_PIN=2'], ['GLADE_MOTOR_IN2_PIN=3'],
])
def test_bridge_rejects_bad_motor_wiring(defines):
    result = preprocess('GLADE_MX1508_WIRING=1', *defines)
    assert result.returncode != 0 and 'error:' in result.stderr
