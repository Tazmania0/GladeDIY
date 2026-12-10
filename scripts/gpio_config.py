"""Validate resolved GPIO wiring in a compiled Zephyr devicetree."""
import re


def verify_gpio_wiring(dts, bridge=False):
    def node(label):
        match = re.search(rf'\b{label}:\s+[\w@-]+\s*\{{(.*?)\n\s*\}};', dts, re.S)
        assert match, f'Missing GPIO node {label}'
        return match[1]

    def cells(body, prop):
        match = re.search(rf'\b{prop}\s*=\s*<([^>]+)>;', body)
        assert match, f'Missing GPIO property {prop}'
        return [value if value.startswith('&') else int(value, 0)
                for value in match[1].split()]

    ports = {}
    # Zephyr DTS output may retain &gpio labels or use numeric phandles.
    # Resolve both to the same port so verification is independent of formatting.
    for port in (0, 1):
        body = node(f'gpio{port}')
        ports[cells(body, 'phandle')[0]] = (port, body)
        ports[f'&gpio{port}'] = (port, body)

    def pin(label, flags):
        values = cells(node(label), 'gpios')
        assert len(values) == 3 and values[0] in ports, f'Invalid {label} GPIO controller'
        port, body = ports[values[0]]
        assert 0 <= values[1] < (32 if port == 0 else 16), f'Invalid {label} GPIO pin'
        assert values[2] == flags, f'Incorrect {label} electrical flags'
        assert 'status = "okay";' in body, f'Disabled {label} GPIO controller'
        return port, values[1], body

    trigger = pin('gl_trigger', 0 if bridge else 0x6)  # active HIGH, open drain
    button = pin('gl_button', 0x11)  # active LOW, pull up
    assert trigger[:2] != button[:2], 'Trigger and button must use different GPIOs'
    if bridge:
        # The driver performs masked writes on one GPIO port; cross-port wiring
        # cannot provide the required simultaneous clear when leaving brake.
        in2 = pin('gl_motor_in2', 0)
        assert in2[0] == trigger[0], 'Motor inputs must share a GPIO port'
        assert in2[:2] not in (trigger[:2], button[:2]), 'Motor GPIO conflict'
    # PORT/SENSE avoids reserving a dedicated GPIOTE channel for the idle button.
    # Check the compiled mask, not just the source pin header's intended value.
    mask = cells(button[2], 'sense-edge-mask')[0]
    assert mask & (1 << button[1]), 'Button GPIO must use its PORT/SENSE interrupt'
    return trigger[:2], button[:2]
