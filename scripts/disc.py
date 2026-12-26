import argparse
import fnmatch
import os
import shutil
import struct
import sys
import zipfile

SECTOR = 2048
MAX_DIRECTORY = 16 << 20  # no real directory is near this (a record is at least 34 bytes); the runtime's disc.cpp uses the same


def warn(message):
    print('disc.py: ' + message, file=sys.stderr)


def safe_name(name):
    # An ISO 9660 name is raw bytes from the image: one that is "." or "..", or holds a path separator, a drive colon or a
    # control byte, would make a path outside the destination folder. Real discs use only letters, digits, "_" and ".".
    return name not in ('', '.', '..') and not any(c in '/\\:' or ord(c) < 32 for c in name)


def inside(destination, path):
    base = os.path.realpath(destination)
    target = os.path.realpath(os.path.join(base, path))
    return os.path.commonpath([base, target]) == base


class Layer:
    def __init__(self, index, base, pvd):
        self.index = index
        self.base = base
        self.volume = pvd[40:72].decode('ascii', 'replace').strip()
        self.sectors = struct.unpack_from('<I', pvd, 80)[0]
        self.root = struct.unpack_from('<I', pvd, 158)[0], struct.unpack_from('<I', pvd, 166)[0]


class Image:
    def __init__(self, path):
        self.path = path
        self.file = open(path, 'rb')
        self.size = os.path.getsize(path)
        self.layers = [Layer(0, 0, self.pvd(16))]
        first = self.layers[0].sectors
        for sector in range(first, min(first + 64, self.size // SECTOR)):
            if self.read(sector, 1)[:6] == b'\x01CD001':
                self.layers.append(Layer(1, sector - 16, self.read(sector, 1)))
                break

    def read(self, sector, count):
        self.file.seek(sector * SECTOR)
        return self.file.read(count * SECTOR)

    def pvd(self, sector):
        data = self.read(sector, 1)
        if data[:6] != b'\x01CD001':
            sys.exit('not an ISO 9660 image: no primary volume descriptor at sector %d' % sector)
        return data

    def files(self):
        for layer in self.layers:
            lba, size = layer.root
            if size < 34:
                sec = self.read(layer.base + lba, 1)
                if len(sec) >= 34 and sec[0] >= 34 and struct.unpack_from('<I', sec, 2)[0] == lba:
                    size = struct.unpack_from('<I', sec, 10)[0]
            yield from self.walk(layer, lba, size, '', 0, set())

    def walk(self, layer, lba, size, prefix, depth, seen):
        # A damaged or crafted image: a directory that points back at a parent is walked once, one that is too deep, too large or
        # whose records run past its end is left out with a warning, and one past the end of the file stops with an error.
        if depth > 16 or layer.base + lba in seen:
            return
        seen.add(layer.base + lba)
        if size > MAX_DIRECTORY:
            warn('damaged directory %r at sector %d: too large (left out)' % (prefix, layer.base + lba))
            return
        data = self.read(layer.base + lba, (size + SECTOR - 1) // SECTOR)
        if len(data) < size:
            sys.exit('%s: the disc image ends early (truncated rip or copy?)' % self.path)
        offset = 0
        while offset < size:
            length = data[offset]
            if length == 0:
                offset = (offset // SECTOR + 1) * SECTOR
                continue
            # ISO 9660 (ECMA-119 9.1): a directory record is 33 bytes plus the name, all inside the directory
            if length < 34 or offset + length > len(data) or 33 + data[offset + 32] > length:
                warn('damaged directory %r at sector %d: a record runs past its end (left out)' % (prefix, layer.base + lba))
                return
            record = data[offset:offset + length]
            offset += length
            extent, extent_size = struct.unpack_from('<I', record, 2)[0], struct.unpack_from('<I', record, 10)[0]
            name = record[33:33 + record[32]]
            if name in (b'\x00', b'\x01'):
                continue
            name = name.decode('ascii', 'replace').split(';')[0]
            if not safe_name(name):
                warn('unsafe name %r in %r left out' % (name, prefix))
                continue
            path = prefix + name
            if record[25] & 2:
                yield from self.walk(layer, extent, extent_size, path + '/', depth + 1, seen)
            else:
                yield path, layer, layer.base + extent, extent_size

    def find(self, path):
        wanted = path.replace('\\', '/').strip('/').upper()
        for entry in self.files():
            if entry[0].upper() == wanted:
                return entry
        return None

    def copy(self, entry, destination):
        path, _, sector, size = entry
        os.makedirs(os.path.dirname(destination) or '.', exist_ok=True)
        self.file.seek(sector * SECTOR)
        with open(destination, 'wb') as out:
            left = size
            while left:
                chunk = self.file.read(min(left, 1 << 22))
                if not chunk:
                    out.close()
                    os.remove(destination)
                    sys.exit('%s: the disc image ends early (truncated rip or copy?) in %s' % (self.path, path))
                out.write(chunk)
                left -= len(chunk)


def info(image):
    for layer in image.layers:
        print('layer %d: volume %s, base sector %d, %d sectors' % (layer.index, layer.volume, layer.base, layer.sectors))
    entry = image.find('SYSTEM.CNF')
    if entry:
        image.file.seek(entry[2] * SECTOR)
        print(image.file.read(entry[3]).decode('ascii', 'replace').strip())


def listing(image):
    for path, layer, sector, size in image.files():
        print('%d %10d %12d  %s' % (layer.index, sector, size, path))


def extract(image, destination, patterns, limit):
    count = 0
    for entry in image.files():
        path, _, _, size = entry
        if patterns and not any(fnmatch.fnmatch(path.upper(), p.upper()) for p in patterns):
            continue
        if not patterns and limit and size > limit:
            print('left in the image: %s (%d MiB)' % (path, size >> 20))
            continue
        if not inside(destination, path):
            sys.exit('refusing to write outside %s: %r' % (destination, path))
        image.copy(entry, os.path.join(destination, path))
        count += 1
    print('%d files extracted to %s' % (count, destination))


def read_at(image, sector, offset, size):
    image.file.seek(sector * SECTOR + offset)
    return image.file.read(size)


def modules(image, destination):
    found = []
    for path, _, sector, size in image.files():
        head = read_at(image, sector, 0, 8)
        if head[:4] in (b'SNR2', b'xff2'):
            found.append((path.replace('/', '_'), sector, 0, size))
        elif head[:4] == b'AFS\0':
            count = struct.unpack_from('<I', head, 4)[0]
            table = read_at(image, sector, 8, min(count * 8, max(size - 8, 0)))
            for index in range(len(table) // 8):
                offset, length = struct.unpack_from('<II', table, index * 8)
                if offset + 4 <= size and read_at(image, sector, offset, 4) == b'SNR2':
                    found.append(('%s_%04d' % (path.replace('/', '_'), index), sector, offset, length))
    os.makedirs(destination, exist_ok=True)
    for name, sector, offset, length in found:
        if not inside(destination, name + '.snr'):
            sys.exit('refusing to write outside %s: %r' % (destination, name))
        with open(os.path.join(destination, name + '.snr'), 'wb') as out:
            out.write(read_at(image, sector, offset, length))
    print('%d relocatable modules (SNR2, xff2) extracted to %s' % (len(found), destination))


RAW_SECTOR = 2352  # a CD dumped as BIN: sync (12 bytes), header (4), [subheader (8) in mode 2], 2048 bytes of data, error codes
SYNC = b'\x00' + b'\xff' * 10 + b'\x00'


OVERLAY_HEADER = 0x40
WINDOW = 0x4000  # the runtime's windows of rewritten code are steps of this size (recomp::kWindowUnit)


def overlay_seed(data):
    """The window image and the entry points of a Metrowerks overlay file ("MWo3": its address, the sizes of text, data and bss, the
    end), or None. The image stops where the text ends: data changes while the game runs, and a changed word would refuse the code."""
    if len(data) < OVERLAY_HEADER or data[:4] != b'MWo3':
        return None
    load, text, size, _, end = struct.unpack_from('<5I', data, 8)
    total = OVERLAY_HEADER + text + size
    if not text or (load | text | size) & 3 or load + total != end or total > len(data):
        return None
    base = load & ~(WINDOW - 1)
    begin, stop = load + OVERLAY_HEADER, load + OVERLAY_HEADER + text
    words = struct.unpack_from('<%dI' % ((text + size) // 4), data, OVERLAY_HEADER)
    code = words[:text // 4]
    entries = {word for word in words[text // 4:] if begin <= word < stop and not word & 3}  # tables of functions
    starts = [0] + [at + 2 for at, word in enumerate(code) if word == 0x03E00008 or word >> 26 == 2]
    for at in starts:  # a function follows a `jr ra` or a tail jump, its delay slot and zeros up to the next 16 bytes
        returned = at and code[at - 2] == 0x03E00008
        while at < len(code) and not code[at]:
            at += 1
        if at < len(code) and (returned or not (begin + 4 * at) & 15):
            entries.add(begin + 4 * at)
    return base, bytes(load - base) + data[:OVERLAY_HEADER + text], sorted(entry - base for entry in entries)


def overlays(image, destination):
    """Writes the code overlays of the disc as a seeds folder: overlays/<base>_<name>.bin and entries.txt."""
    folder = os.path.join(destination, 'overlays')
    os.makedirs(folder, exist_ok=True)
    lines = []
    for path, _, sector, size in image.files():
        if size > 1 << 24 or read_at(image, sector, 0, 4) != b'MWo3':
            continue
        seed = overlay_seed(read_at(image, sector, 0, size))
        if not seed:
            warn('%s: not an overlay this knows (left out)' % path)
            continue
        base, code, entries = seed
        name = '%08X_%s' % (base, ''.join(c if c.isalnum() else '_' for c in os.path.splitext(os.path.basename(path))[0]))
        with open(os.path.join(folder, name + '.bin'), 'wb') as out:
            out.write(code)
        lines.append(''.join('%s:%x\n' % (name, entry) for entry in entries))
        print('%s: %d KiB of code, %d entry points' % (name, len(code) >> 10, len(entries)))
    with open(os.path.join(destination, 'entries.txt'), 'w', newline='\n') as out:
        out.writelines(lines)
    print('%d code overlays extracted to %s' % (len(lines), destination))


RAW_SECTOR = 2352  # a CD dumped as BIN: sync (12 bytes), header (4), [subheader (8) in mode 2], 2048 bytes of data, error codes
SYNC = b'\x00' + b'\xff' * 10 + b'\x00'


def open_source(source):
    """The stream of the image that `source` stands for: an .iso/.bin/.img as it is, a .cue (the file its FILE line names), or the
    biggest .iso (else .bin, else .img) inside a .zip."""
    lower = source.lower()
    if lower.endswith('.zip'):
        archive = zipfile.ZipFile(source)
        members = archive.infolist()
        for ending in ('.iso', '.bin', '.img'):
            found = [m for m in members if m.filename.lower().endswith(ending)]
            if found:
                return archive.open(max(found, key=lambda m: m.file_size))
        sys.exit('no .iso, .bin or .img inside the archive')
    if lower.endswith('.cue'):
        with open(source, errors='replace') as cue:
            for line in cue:
                line = line.strip()
                if not line.upper().startswith('FILE'):
                    continue
                parts = line.split('"')
                # FILE "name with spaces.bin" BINARY, or FILE name.bin BINARY
                name = parts[1] if len(parts) >= 3 else (line.split()[1] if len(line.split()) >= 2 else '')
                path = os.path.join(os.path.dirname(source), name.replace('\\', os.sep))
                if not name or not os.path.isfile(path):
                    sys.exit('the cue sheet names a file that is not next to it: ' + name)
                return open(path, 'rb')
        sys.exit('the cue sheet names no file')
    return open(source, 'rb')


def to_iso(source, target):
    """Write `source` as a plain .iso with 2048-byte sectors. A CD dumped with 2352-byte sectors has the data cut out of every
    sector (the data track only: the copy ends at the first sector without the sync pattern, e.g. where audio tracks begin);
    anything else is copied as it is. The file appears only when the whole copy worked."""
    part = target + '.part'
    try:
        with open_source(source) as src, open(part, 'wb') as dst:
            first = src.read(RAW_SECTOR)
            if len(first) < RAW_SECTOR or first[:12] != SYNC:
                dst.write(first)
                shutil.copyfileobj(src, dst, 1 << 24)
            else:
                # the mode byte of the header: 1 = 2048 bytes follow the header, 2 (XA) = an 8-byte subheader comes first
                start = 16 if first[15] == 1 else 24
                sector = first
                while len(sector) == RAW_SECTOR and sector[:12] == SYNC:
                    dst.write(sector[start:start + SECTOR])
                    sector = src.read(RAW_SECTOR)
        os.replace(part, target)
    finally:
        if os.path.exists(part):
            os.remove(part)


def main():
    sys.stdout.reconfigure(newline='\n')
    parser = argparse.ArgumentParser(description='Read files from PS2 CD and DVD images, including both layers of a DVD9.')
    parser.add_argument('command', choices=['info', 'list', 'extract', 'modules', 'overlays', 'iso'])
    parser.add_argument('image')
    parser.add_argument('destination', nargs='?')
    parser.add_argument('patterns', nargs='*', help='paths or globs to extract, everything below --limit if omitted')
    parser.add_argument('--limit', type=int, default=64, help='MiB; larger files stay in the image unless named')
    args = parser.parse_args()
    if args.command == 'iso':
        # iso <source> <target.iso>: source is an .iso, .bin, .img, .cue or a .zip holding one (follows upstream 0d72093)
        if not args.destination:
            parser.error('iso needs the .iso file to write')
        to_iso(args.image, args.destination)
        return
    image = Image(args.image)
    if args.command == 'info':
        info(image)
    elif args.command == 'list':
        listing(image)
    elif args.command == 'modules':
        if not args.destination:
            parser.error('modules needs a destination folder')
        modules(image, args.destination)
    elif args.command == 'overlays':
        if not args.destination:
            parser.error('overlays needs a destination folder')
        overlays(image, args.destination)
    else:
        if not args.destination:
            parser.error('extract needs a destination folder')
        extract(image, args.destination, args.patterns, args.limit << 20)


if __name__ == '__main__':
    main()
