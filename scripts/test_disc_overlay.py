"""python scripts/test_disc_overlay.py: the seed made from an overlay file of the disc (disc.py overlay_seed)."""
import struct

from disc import overlay_seed

JR, NOP, J, ADDIU = 0x03E00008, 0, 0x08040000, 0x27BDFFF0
LOAD = 0x515B00
code = [NOP, NOP, NOP, NOP,       # +00 padding
        ADDIU, JR, NOP, NOP,      # +10 the first function
        ADDIU, J, ADDIU, NOP,     # +20 after a return; ends with a tail jump
        ADDIU, J, NOP, ADDIU,     # +30 after a tail jump; a jump inside a function, what follows is not at 16 bytes
        JR, NOP, JR, NOP]         # +48 after a return, not at 16 bytes
data = [LOAD + 0x40 + 0x3C, LOAD + 0x40 + 0x1000, 7, 0]   # one pointer to the text
end = LOAD + 0x40 + 4 * (len(code) + len(data))
image = struct.pack('<4s7I', b'MWo3', 2, LOAD, 4 * len(code), 4 * len(data), 0, end, end).ljust(0x40, b'\0') + struct.pack('<%dI' % (len(code) + len(data)), *code, *data)

base, window, entries = overlay_seed(image)
assert base == 0x514000
assert window == bytes(0x1B00) + image[:0x40 + 4 * len(code)], 'the data must stay out: it changes while the game runs'
assert entries == [0x1B40 + at for at in (0x10, 0x20, 0x30, 0x3C, 0x48)], [hex(e) for e in entries]
assert overlay_seed(b'xxxx' + image[4:]) is None
assert overlay_seed(image[:-4]) is None
print('ok')
