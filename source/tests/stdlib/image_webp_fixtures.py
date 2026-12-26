"""Writes image_webp_fixtures.hpp: WebP files and the pixels the format's reference decoder reads from them.

    python image_webp_fixtures.py [--header <path>] [--ffmpeg <path>] [--dump <dir>]

The files come from libwebp's encoder, through Pillow (built with WebP) and through ffmpeg (built with libwebp) for the
encoder presets Pillow does not expose, and from this script's own chunk writer for the layouts encoders do not write
(raw and filtered alpha, a first frame placed inside its canvas, an unknown chunk, a marked EXIF block). The reference
pixels are libwebp's decoder's, through Pillow. The image:: tests hold the in-house decoder to them, so the reference is
independent of the code under test, and nothing third-party enters the repository: only files and pixels.

Each row is a file and the FNV-1a hash of the R, G, B, A bytes of its pixels. VP8 decoding is exact by its specification
and the colour conversion is libwebp's, so a lossy file is held to its hash like a lossless one, and no reference pixels
are embedded: --dump writes each file and its reference pixels, as a PNG, to a folder for a decode that disagrees.
"""

import argparse
import io
import math
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile

from PIL import Image, features

if not features.check("webp"):
	sys.exit("image_webp_fixtures.py: this Pillow has no WebP support")


# --- source images: drawn here from fixed seeds, so every run writes the same files ---------------------------------------

def photo(a_width, a_height, a_seed=7):
	# smooth colour fields with two soft blobs and a little grain: what a photograph looks like to a codec
	generator = random.Random(a_seed)
	image = Image.new("RGB", (a_width, a_height))
	pixels = []
	for y in range(a_height):
		for x in range(a_width):
			u = x / max(1, a_width - 1)
			v = y / max(1, a_height - 1)
			blob = math.exp(-((u - 0.3) ** 2 + (v - 0.4) ** 2) * 12)
			ring = math.exp(-((u - 0.75) ** 2 + (v - 0.7) ** 2) * 30)
			r = 60 + 150 * u + 40 * math.sin(v * 7) + 50 * blob
			g = 40 + 120 * v + 60 * ring + 30 * math.cos(u * 9)
			b = 90 + 100 * (1 - u) * v + 70 * blob - 40 * ring
			grain = generator.randint(-6, 6)
			pixels.append(tuple(max(0, min(255, int(c + grain))) for c in (r, g, b)))
	image.putdata(pixels)
	return image


def edges(a_width, a_height):
	# hard edges, thin lines and a checkerboard corner: where intra prediction and the loop filter work hardest
	image = Image.new("RGB", (a_width, a_height))
	pixels = []
	for y in range(a_height):
		for x in range(a_width):
			if x < a_width // 3 and y < a_height // 2:
				c = (255, 255, 255) if (x // 2 + y // 2) % 2 == 0 else (0, 0, 0)
			elif abs(x - 2 * y) < 2:
				c = (220, 30, 40)
			elif x % 7 == 0:
				c = (20, 40, 200)
			elif y > a_height * 2 // 3:
				c = (30 + 6 * x % 200, 180, 90)
			else:
				c = (240, 200, 60)
			pixels.append(c)
	image.putdata(pixels)
	return image


def noise(a_width, a_height, a_seed=11):
	generator = random.Random(a_seed)
	image = Image.new("RGB", (a_width, a_height))
	image.putdata([(generator.randrange(256), generator.randrange(256), generator.randrange(256)) for _ in range(a_width * a_height)])
	return image


def gradient(a_width, a_height):
	image = Image.new("RGB", (a_width, a_height))
	image.putdata([(x * 255 // max(1, a_width - 1), y * 255 // max(1, a_height - 1), 128) for y in range(a_height) for x in range(a_width)])
	return image


def with_alpha(a_image):
	# alpha that falls off from the centre, a fully transparent band whose colours differ, and an opaque corner
	width, height = a_image.size
	image = a_image.convert("RGBA")
	pixels = []
	for y in range(height):
		for x in range(width):
			r, g, b, _ = image.getpixel((x, y))
			distance = math.hypot(x - width / 2, y - height / 2) / math.hypot(width / 2, height / 2)
			alpha = max(0, min(255, int(255 * (1.1 - distance))))
			if y < 2:
				alpha = 0
				r, g, b = (x * 37) % 256, 90, 200
			if x > width - 4 and y > height - 4:
				alpha = 255
			pixels.append((r, g, b, alpha))
	image.putdata(pixels)
	return image


def palette(a_width, a_height, a_colours, a_seed=5):
	generator = random.Random(a_seed)
	colours = [(generator.randrange(256), generator.randrange(256), generator.randrange(256), generator.choice((255, 255, 128, 0))) for _ in range(a_colours)]
	image = Image.new("RGBA", (a_width, a_height))
	image.putdata([colours[((x // 3) + (y // 2) * 5 + generator.randrange(2)) % a_colours] for y in range(a_height) for x in range(a_width)])
	return image


# --- encoding and chunks ---------------------------------------------------------------------------------------------------

def encode(a_image, **a_options):
	out = io.BytesIO()
	a_image.save(out, "WEBP", **a_options)
	return out.getvalue()


def chunks(a_file):
	assert a_file[:4] == b"RIFF" and a_file[8:12] == b"WEBP"
	result = []
	at = 12
	end = 8 + struct.unpack("<I", a_file[4:8])[0]
	while at + 8 <= end:
		tag = a_file[at:at + 4]
		size = struct.unpack("<I", a_file[at + 4:at + 8])[0]
		result.append((tag, a_file[at + 8:at + 8 + size]))
		at += 8 + size + (size & 1)
	return result


def chunk(a_tag, a_payload):
	return a_tag + struct.pack("<I", len(a_payload)) + a_payload + (b"\0" if len(a_payload) & 1 else b"")


def riff(a_chunks):
	body = b"WEBP" + b"".join(a_chunks)
	return b"RIFF" + struct.pack("<I", len(body)) + body


def vp8x(a_flags, a_width, a_height):
	return chunk(b"VP8X", bytes([a_flags, 0, 0, 0]) + (a_width - 1).to_bytes(3, "little") + (a_height - 1).to_bytes(3, "little"))


def anmf(a_x, a_y, a_width, a_height, a_duration, a_flags, a_frame_chunks):
	header = (a_x // 2).to_bytes(3, "little") + (a_y // 2).to_bytes(3, "little") + (a_width - 1).to_bytes(3, "little") + \
		(a_height - 1).to_bytes(3, "little") + a_duration.to_bytes(3, "little") + bytes([a_flags])
	return chunk(b"ANMF", header + b"".join(a_frame_chunks))


def bitstream_chunks(a_file):
	# the alpha and bitstream chunks of a still file, as they would sit in a frame
	return [chunk(tag, payload) for tag, payload in chunks(a_file) if tag in (b"ALPH", b"VP8 ", b"VP8L")]


def filtered_alpha(a_alpha, a_width, a_height, a_filter):
	# the forward form of ALPH's filters: each value less its prediction, modulo 256
	out = bytearray(len(a_alpha))
	for y in range(a_height):
		for x in range(a_width):
			at = y * a_width + x
			if y == 0:
				prediction = 0 if x == 0 else a_alpha[at - 1]
			elif x == 0:
				prediction = a_alpha[at - a_width]
			elif a_filter == 1:
				prediction = a_alpha[at - 1]
			elif a_filter == 2:
				prediction = a_alpha[at - a_width]
			else:
				prediction = max(0, min(255, a_alpha[at - 1] + a_alpha[at - a_width] - a_alpha[at - a_width - 1]))
			out[at] = (a_alpha[at] - prediction) % 256
	return bytes(out)


def exif_orientation(a_orientation, a_little=True):
	# a TIFF header and an IFD0 holding only Orientation
	if a_little:
		return b"II*\0" + struct.pack("<I", 8) + struct.pack("<H", 1) + struct.pack("<HHIHH", 0x0112, 3, 1, a_orientation, 0) + struct.pack("<I", 0)
	return b"MM\0*" + struct.pack(">I", 8) + struct.pack(">H", 1) + struct.pack(">HHIHH", 0x0112, 3, 1, a_orientation, 0) + struct.pack(">I", 0)


def reference(a_file):
	image = Image.open(io.BytesIO(a_file))
	image.seek(0)
	return image.convert("RGBA")


# --- a VP8 transcoder: every symbol of a key frame read and written again with the probability it was coded at, so a header
# field the encoder never varies (the simple loop filter, sharpness, loop filter deltas, segment values as deltas) can be
# set, and the tokens can be split across several partitions. libwebp decodes each result as the reference. -----------------

def spec_tables():
	# RFC 6386's tables, read from the decoder's source; were they wrong there, libwebp would read the transcoded file
	# differently from the in-house decoder, and the fixture would fail
	source = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "implementation", "stdlib", "image_webp_lossy.cpp"), encoding="utf-8").read()

	def numbers(a_name, a_count):
		start = source.index(a_name)
		body = source[source.index("{", start):source.index("};", start)]
		values = [int(n) for n in __import__("re").findall(r"-?\d+", body)]
		assert len(values) == a_count, (a_name, len(values))
		return values
	return numbers("k_kf_bmode[10][10][9]", 900), numbers("k_coefficient_update[4][8][3][11]", 1056), numbers("k_coefficient_default[4][8][3][11]", 1056)


K_KF_BMODE, K_COEFFICIENT_UPDATE, K_COEFFICIENT_DEFAULT = spec_tables()
K_BAND = [0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 0]
K_CATEGORIES = [[173, 148, 140], [176, 155, 140, 135], [180, 157, 141, 134, 130], [254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129]]
K_YMODE_TREE, K_YMODE_PROBABILITY = [-4, 2, 4, 6, 0, -1, -2, -3], [145, 156, 163, 128]
K_UV_TREE, K_UV_PROBABILITY = [0, 2, -1, 4, -2, -3], [142, 114, 183]
K_BMODE_TREE = [0, 2, -1, 4, -2, 6, 8, 12, -3, 10, -5, -6, -4, 14, -7, 16, -8, -9]
K_SEGMENT_TREE = [2, 4, 0, -1, -2, -3]


class BoolReader:
	# RFC 6386 section 7's decoder, bytes past the end reading as zero
	def __init__(self, a_data):
		self.data, self.at, self.value, self.bits, self.range = a_data, 0, 0, -8, 255

	def bit(self, a_probability):
		if self.bits < 0:
			self.value = (self.value << 8) | (self.data[self.at] if self.at < len(self.data) else 0)
			self.at += 1
			self.bits += 8
		split = 1 + (((self.range - 1) * a_probability) >> 8)
		if (self.value >> self.bits) >= split:
			self.range -= split
			self.value -= split << self.bits
			result = 1
		else:
			self.range = split
			result = 0
		while self.range < 128:
			self.range <<= 1
			self.bits -= 1
		return result


class BoolWriter:
	# RFC 6386 section 7.3's encoder
	def __init__(self):
		self.out, self.range, self.bottom, self.count = bytearray(), 255, 0, 24

	def carry(self):
		at = len(self.out) - 1
		while self.out[at] == 255:
			self.out[at] = 0
			at -= 1
		self.out[at] += 1

	def put(self, a_bit, a_probability):
		split = 1 + (((self.range - 1) * a_probability) >> 8)
		if a_bit:
			self.bottom += split
			self.range -= split
		else:
			self.range = split
		while self.range < 128:
			self.range <<= 1
			if self.bottom & (1 << 31):
				self.carry()
			self.bottom = (self.bottom << 1) & 0xffffffff
			self.count -= 1
			if self.count == 0:
				self.out.append((self.bottom >> 24) & 0xff)
				self.bottom &= (1 << 24) - 1
				self.count = 8

	def literal(self, a_bits, a_value):
		for shift in reversed(range(a_bits)):
			self.put((a_value >> shift) & 1, 128)

	def signed(self, a_bits, a_value):
		self.put(1, 128)
		self.literal(a_bits, abs(a_value))
		self.put(1 if a_value < 0 else 0, 128)

	def finish(self):
		c, v = self.count, self.bottom
		if v & (1 << (32 - c)):
			self.carry()
		v = (v << (c & 7)) & 0xffffffff
		c >>= 3
		while c > 0:
			v = (v << 8) & 0xffffffff
			c -= 1
		for _ in range(4):
			self.out.append((v >> 24) & 0xff)
			v = (v << 8) & 0xffffffff
		return bytes(self.out)


def transcode_vp8(a_payload, filter_type=None, sharpness=None, deltas=None, segment_deltas=False, partitions=None):
	tag = a_payload[0] | (a_payload[1] << 8) | (a_payload[2] << 16)
	first_size = tag >> 5
	width = (a_payload[6] | (a_payload[7] << 8)) & 0x3fff
	height = (a_payload[8] | (a_payload[9] << 8)) & 0x3fff
	first = a_payload[10:10 + first_size]
	rest = a_payload[10 + first_size:]
	header = BoolReader(first)
	out = BoolWriter()

	def copy(a_probability):
		value = header.bit(a_probability)
		out.put(value, a_probability)
		return value

	def read_literal(a_bits):
		value = 0
		for _ in range(a_bits):
			value = (value << 1) | header.bit(128)
		return value

	def copy_literal(a_bits):
		value = read_literal(a_bits)
		out.literal(a_bits, value)
		return value

	def copy_signed(a_bits):
		# a flag, then a magnitude and a sign
		if not copy(128):
			return 0
		magnitude = copy_literal(a_bits)
		return -magnitude if copy(128) else magnitude

	# a first pass for the base quantizer and filter level, which the segment header comes before
	probe = BoolReader(first)

	def probe_literal(a_bits):
		value = 0
		for _ in range(a_bits):
			value = (value << 1) | probe.bit(128)
		return value

	def probe_signed(a_bits):
		if not probe_literal(1):
			return 0
		magnitude = probe_literal(a_bits)
		return -magnitude if probe_literal(1) else magnitude
	probe_literal(2)
	if probe_literal(1):
		probe_map = probe_literal(1)
		if probe_literal(1):
			probe_literal(1)
			[probe_signed(7) for _ in range(4)]
			[probe_signed(6) for _ in range(4)]
		if probe_map:
			[probe_literal(8) if probe_literal(1) else 0 for _ in range(3)]
	probe_literal(1)
	base_level = probe_literal(6)
	probe_literal(3)
	if probe_literal(1) and probe_literal(1):
		[probe_signed(6) for _ in range(8)]
	probe_literal(2)
	base_q = probe_literal(7)

	copy_literal(2)
	update_map = False
	segment_probabilities = [255, 255, 255]
	if copy_literal(1):
		update_map = copy_literal(1)
		if copy_literal(1):
			absolute = read_literal(1)
			quantizers = [(read_literal(7) * (-1 if read_literal(1) else 1)) if read_literal(1) else 0 for _ in range(4)]
			filters = [(read_literal(6) * (-1 if read_literal(1) else 1)) if read_literal(1) else 0 for _ in range(4)]
			if segment_deltas and absolute:
				quantizers = [q - base_q for q in quantizers]
				filters = [f - base_level for f in filters]
				absolute = 0
			out.literal(1, absolute)
			for value, bits in [(q, 7) for q in quantizers] + [(f, 6) for f in filters]:
				out.signed(bits, value)
		if update_map:
			segment_probabilities = [copy_literal(8) if copy(128) else 255 for _ in range(3)]
	original_filter = read_literal(1)
	out.literal(1, original_filter if filter_type is None else filter_type)
	copy_literal(6)
	if sharpness is None:
		copy_literal(3)
	else:
		read_literal(3)
		out.literal(3, sharpness)
	if deltas is None:
		if copy_literal(1) and copy_literal(1):
			[copy_signed(6) for _ in range(8)]
	else:
		if read_literal(1) and read_literal(1):
			[read_literal(7) if read_literal(1) else 0 for _ in range(8)]
		out.literal(1, 1)
		out.literal(1, 1)
		for value in deltas:
			if value:
				out.signed(6, value)
			else:
				out.put(0, 128)
	old_parts = 1 << read_literal(2)
	new_parts = partitions if partitions is not None else old_parts
	out.literal(2, {1: 0, 2: 1, 4: 2, 8: 3}[new_parts])
	copy_literal(7)
	[copy_signed(4) for _ in range(5)]
	copy_literal(1)
	probabilities = list(K_COEFFICIENT_DEFAULT)
	for i in range(1056):
		if copy(K_COEFFICIENT_UPDATE[i]):
			probabilities[i] = copy_literal(8)
	use_skip = copy_literal(1)
	skip_probability = copy_literal(8) if use_skip else 0

	# the token partitions as they were, and one writer for each new one
	table = 3 * (old_parts - 1)
	readers = []
	at = table
	for p in range(old_parts):
		size = (rest[3 * p] | (rest[3 * p + 1] << 8) | (rest[3 * p + 2] << 16)) if p + 1 < old_parts else len(rest) - at
		readers.append(BoolReader(rest[at:at + size]))
		at += size
	writers = [BoolWriter() for _ in range(new_parts)]

	def probability(a_type, a_band, a_context):
		return probabilities[((a_type * 8 + a_band) * 3 + a_context) * 11:][:11]

	def copy_tree(a_tree, a_probabilities):
		at = 0
		while True:
			at = a_tree[at + copy(a_probabilities[at >> 1])]
			if at <= 0:
				return -at

	mb_width, mb_height = (width + 15) // 16, (height + 15) // 16
	top_modes = [0] * (mb_width * 4)
	top_contexts = [[0] * 9 for _ in range(mb_width)]
	for mb_y in range(mb_height):
		tokens_in, tokens_out = readers[mb_y % old_parts], writers[mb_y % new_parts]

		def token(a_probability):
			value = tokens_in.bit(a_probability)
			tokens_out.put(value, a_probability)
			return value

		def block(a_type, a_context, a_first):
			n = a_first
			p = probability(a_type, K_BAND[n], a_context)
			while n < 16:
				if not token(p[0]):
					return n
				while not token(p[1]):
					n += 1
					if n == 16:
						return 16
					p = probability(a_type, K_BAND[n], 0)
				if not token(p[2]):
					context = 1
				else:
					context = 2
					if not token(p[3]):
						if token(p[4]):
							token(p[5])
					elif not token(p[6]):
						if not token(p[7]):
							token(159)
						else:
							token(165)
							token(145)
					else:
						high = token(p[8])
						for each in K_CATEGORIES[2 * high + token(p[9 + high])]:
							token(each)
				token(128)
				n += 1
				p = probability(a_type, K_BAND[n], context)
			return 16

		left_modes = [0] * 4
		left = [0] * 9
		for mb_x in range(mb_width):
			if update_map:
				copy_tree(K_SEGMENT_TREE, segment_probabilities)
			skip = copy(skip_probability) if use_skip else 0
			y_mode = copy_tree(K_YMODE_TREE, K_YMODE_PROBABILITY)
			top = top_modes[mb_x * 4:mb_x * 4 + 4]
			if y_mode == 4:
				for y in range(4):
					mode = left_modes[y]
					for x in range(4):
						mode = copy_tree(K_BMODE_TREE, K_KF_BMODE[(top[x] * 10 + mode) * 9:][:9])
						top[x] = mode
					left_modes[y] = mode
			else:
				implied = [0, 2, 3, 1][y_mode]
				top = [implied] * 4
				left_modes = [implied] * 4
			top_modes[mb_x * 4:mb_x * 4 + 4] = top
			copy_tree(K_UV_TREE, K_UV_PROBABILITY)
			# the contexts: luma 0 to 3, U 4 and 5, V 6 and 7, Y2 8
			above = top_contexts[mb_x]
			if skip:
				for i in range(8):
					above[i] = left[i] = 0
				if y_mode != 4:
					above[8] = left[8] = 0
				continue
			luma_type, first = 3, 0
			if y_mode != 4:
				reached = block(1, above[8] + left[8], 0)
				above[8] = left[8] = 1 if reached > 0 else 0
				luma_type, first = 0, 1
			for y in range(4):
				for x in range(4):
					reached = block(luma_type, above[x] + left[y], first)
					above[x] = left[y] = 1 if reached > first else 0
			for plane in (4, 6):
				for y in range(2):
					for x in range(2):
						reached = block(2, above[plane + x] + left[plane + y], 0)
						above[plane + x] = left[plane + y] = 1 if reached > 0 else 0

	first_out = out.finish()
	parts = [w.finish() for w in writers]
	sizes = b"".join(len(p).to_bytes(3, "little") for p in parts[:-1])
	new_tag = (tag & 0x1f) | (len(first_out) << 5)
	return new_tag.to_bytes(3, "little") + a_payload[3:10] + first_out + sizes + b"".join(parts), {"skip": bool(use_skip)}


def transcoded(a_file, **a_changes):
	# a lossy file with its VP8 chunk transcoded
	return riff([chunk(tag, transcode_vp8(payload, **a_changes)[0] if tag == b"VP8 " else payload) for tag, payload in chunks(a_file)])


def uses_skip(a_file):
	# whether a lossy file's frame header turns on the per-macroblock skip flag
	return transcode_vp8([payload for tag, payload in chunks(a_file) if tag == b"VP8 "][0])[1]["skip"]


def same_pixels(a_first, a_second):
	return reference(a_first).tobytes() == reference(a_second).tobytes()


# --- the fixtures ----------------------------------------------------------------------------------------------------------

def build(a_ffmpeg):
	rows = []

	def add(a_name, a_file):
		rows.append((a_name, a_file))

	photo_64x48 = photo(64, 48)
	alpha_33x17 = with_alpha(photo(33, 17, 3))
	lossy_q75 = encode(photo_64x48, quality=75)
	lossy_161x83 = encode(photo(161, 83, 9), quality=70)

	# lossless: the predictor, colour and subtract-green transforms at several efforts, colour indexing at each packing,
	# the colour cache and meta prefix codes on the larger image, and exact colours under transparent pixels
	add("webp_lossless_photo_64x48", encode(photo_64x48, lossless=True, method=4))
	add("webp_lossless_photo_fast_64x48", encode(photo_64x48, lossless=True, method=0, quality=0))
	add("webp_lossless_photo_slow_64x48", encode(photo_64x48, lossless=True, method=6, quality=100))
	add("webp_lossless_gradient_40x30", encode(gradient(40, 30), lossless=True))
	add("webp_lossless_noise_24x24", encode(noise(24, 24), lossless=True))
	add("webp_lossless_alpha_33x17", encode(alpha_33x17, lossless=True, exact=True))
	add("webp_lossless_palette2_13x9", encode(palette(13, 9, 2), lossless=True, exact=True))
	add("webp_lossless_palette4_17x9", encode(palette(17, 9, 4), lossless=True, exact=True))
	add("webp_lossless_palette16_21x11", encode(palette(21, 11, 16), lossless=True, exact=True))
	add("webp_lossless_palette200_32x32", encode(palette(32, 32, 200), lossless=True, exact=True))
	add("webp_lossless_1x1", encode(photo(1, 1), lossless=True))
	add("webp_lossless_photo_161x83", encode(photo(161, 83, 9), lossless=True, method=6, quality=100))

	# lossy: quantizers from coarse to fine, the encoder's fastest and slowest searches (whole-block and subblock modes),
	# sizes that are not whole macroblocks, and several macroblock rows
	add("webp_lossy_photo_q75_64x48", lossy_q75)
	add("webp_lossy_photo_q10_64x48", encode(photo_64x48, quality=10))
	add("webp_lossy_photo_q95_slow_64x48", encode(photo_64x48, quality=95, method=6))
	add("webp_lossy_photo_q50_fast_64x48", encode(photo_64x48, quality=50, method=0))
	add("webp_lossy_edges_37x23", encode(edges(37, 23), quality=75))
	add("webp_lossy_noise_24x24", encode(noise(24, 24), quality=60))
	add("webp_lossy_1x1", encode(photo(1, 1), quality=75))
	add("webp_lossy_3x5", encode(photo(3, 5), quality=75))
	add("webp_lossy_17x1", encode(photo(17, 1), quality=75))
	add("webp_lossy_photo_161x83", lossy_161x83)

	# the transcoded frames: the simple loop filter, the largest sharpness, loop filter deltas, segment values as deltas, the
	# tokens in four and eight partitions, and an image flat enough that the encoder turns the skip flag on
	assert same_pixels(transcoded(lossy_q75), lossy_q75), "the transcoder changes a file it was asked not to change"
	add("webp_lossy_simple_filter_64x48", transcoded(lossy_q75, filter_type=1))
	add("webp_lossy_simple_filter_sharpness_6_64x48", transcoded(lossy_q75, filter_type=1, sharpness=6))
	add("webp_lossy_sharpness_7_64x48", transcoded(lossy_q75, sharpness=7))
	add("webp_lossy_loop_filter_deltas_64x48", transcoded(lossy_q75, deltas=[5, -2, 3, 1, -9, 4, -1, 2]))
	segment_deltas = transcoded(lossy_q75, segment_deltas=True)
	assert same_pixels(segment_deltas, lossy_q75), "segment values as deltas changed the image"
	add("webp_lossy_segment_deltas_64x48", segment_deltas)
	for count in (4, 8):
		split = transcoded(lossy_161x83, partitions=count)
		assert same_pixels(split, lossy_161x83), "splitting the tokens changed the image"
		add("webp_lossy_%d_partitions_161x83" % count, split)
	flat = Image.new("RGB", (96, 64), (40, 120, 200))
	flat.paste((230, 230, 30), (20, 10, 60, 40))
	flat.paste((200, 40, 40), (70, 30, 90, 60))
	skipping = encode(flat, quality=60, method=0)
	assert uses_skip(skipping), "the flat image did not turn the skip flag on"
	add("webp_lossy_flat_skip_96x64", skipping)

	# lossy with alpha: alpha compressed losslessly, alpha with level reduction, and ALPH rewritten raw under each filter
	lossy_alpha = encode(alpha_33x17, quality=80, alpha_quality=100)
	add("webp_lossy_alpha_33x17", lossy_alpha)
	add("webp_lossy_alpha_reduced_33x17", encode(alpha_33x17, quality=80, alpha_quality=30))
	alpha_plane = bytes(reference(lossy_alpha).getchannel("A").tobytes())
	for filter_method in range(4):
		rewritten = []
		for tag, payload in chunks(lossy_alpha):
			if tag == b"ALPH":
				payload = bytes([filter_method << 2]) + filtered_alpha(alpha_plane, 33, 17, filter_method)
			rewritten.append(chunk(tag, payload))
		add("webp_lossy_alpha_raw_filter%d_33x17" % filter_method, riff(rewritten))

	# the encoder's presets: loop filter sharpness, no loop filter, two segments
	if a_ffmpeg:
		with tempfile.TemporaryDirectory() as folder:
			source = os.path.join(folder, "photo.png")
			photo_64x48.save(source)
			for preset in ("picture", "photo", "drawing", "icon", "text"):
				target = os.path.join(folder, preset + ".webp")
				subprocess.run([a_ffmpeg, "-y", "-loglevel", "error", "-i", source, "-c:v", "libwebp", "-preset", preset, "-quality", "70", "-frames:v", "1", target], check=True)
				with open(target, "rb") as file:
					add("webp_lossy_preset_%s_64x48" % preset, file.read())

	# the extended format: EXIF orientation in either byte order, marked or not, an ICC profile, an unknown chunk
	small_9x5 = photo(9, 5, 13)
	add("webp_exif_orientation_6_lossy_33x17", encode(photo(33, 17, 3), quality=80, exif=exif_orientation(6)))
	lossless_9x5 = encode(small_9x5, lossless=True)
	vp8l_9x5 = [chunk(tag, payload) for tag, payload in chunks(lossless_9x5)]
	add("webp_exif_orientation_3_lossless_9x5", riff([vp8x(0x08, 9, 5)] + vp8l_9x5 + [chunk(b"EXIF", exif_orientation(3, False))]))
	add("webp_exif_marked_orientation_8_lossless_9x5", riff([vp8x(0x08, 9, 5)] + vp8l_9x5 + [chunk(b"EXIF", b"Exif\0\0" + exif_orientation(8))]))
	add("webp_icc_lossy_24x16", encode(photo(24, 16, 17), quality=70, icc_profile=bytes(range(200))))
	add("webp_unknown_chunk_lossless_9x5", riff([vp8x(0, 9, 5), chunk(b"ZZZZ", b"skip me")] + vp8l_9x5 + [chunk(b"QQQ ", b"odd")]))

	# animation: the first frame of an encoder's animation, and first frames placed inside a larger canvas (lossless with
	# colours under transparent pixels, and lossy with alpha), each followed by a second frame
	frames = [photo(24, 16, 21), photo(24, 16, 23)]
	out = io.BytesIO()
	frames[0].save(out, "WEBP", save_all=True, append_images=frames[1:], duration=80, loop=0, quality=80)
	add("webp_animated_lossy_24x16", out.getvalue())
	inner = with_alpha(photo(12, 8, 25))
	second = bitstream_chunks(encode(photo(30, 20, 27), lossless=True))
	add("webp_animated_frame_offset_lossless_30x20", riff([vp8x(0x12, 30, 20), chunk(b"ANIM", bytes([255, 255, 255, 255, 0, 0])),
		anmf(6, 4, 12, 8, 100, 0x00, bitstream_chunks(encode(inner, lossless=True, exact=True))), anmf(0, 0, 30, 20, 100, 0x02, second)]))
	add("webp_animated_frame_offset_lossy_alpha_30x20", riff([vp8x(0x12, 30, 20), chunk(b"ANIM", bytes([0, 0, 0, 0, 0, 0])),
		anmf(10, 2, 12, 8, 100, 0x02, bitstream_chunks(encode(inner, quality=80))), anmf(0, 0, 30, 20, 100, 0x00, second)]))
	return rows


# --- the header -------------------------------------------------------------------------------------------------------------

def fnv(a_bytes):
	value = 14695981039346656037
	for b in a_bytes:
		value = ((value ^ b) * 1099511628211) & 0xffffffffffffffff
	return value


def array(a_name, a_bytes):
	lines = ["\tinline constexpr unsigned char %s[] = {" % a_name]
	for at in range(0, len(a_bytes), 32):
		lines.append("\t\t" + ",".join(str(b) for b in a_bytes[at:at + 32]) + ",")
	lines.append("\t};")
	return "\n".join(lines)


def main():
	parser = argparse.ArgumentParser()
	parser.add_argument("--header", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "image_webp_fixtures.hpp"))
	parser.add_argument("--ffmpeg", default=shutil.which("ffmpeg"))
	parser.add_argument("--dump", default="")
	arguments = parser.parse_args()
	if not arguments.ffmpeg:
		sys.exit("image_webp_fixtures.py: no ffmpeg (pass --ffmpeg); its libwebp writes the preset fixtures")

	rows = build(arguments.ffmpeg)
	arrays = []
	table = []
	for name, file in rows:
		pixels = reference(file)
		symbol = "k_" + name
		arrays.append(array(symbol, file))
		table.append('\t\t{"%s", "webp", %s, sizeof(%s), %d, %d, 0x%016xull, nullptr, 0},' % (name, symbol, symbol, pixels.width, pixels.height, fnv(pixels.tobytes())))
		if arguments.dump:
			os.makedirs(arguments.dump, exist_ok=True)
			with open(os.path.join(arguments.dump, name + ".webp"), "wb") as out:
				out.write(file)
			pixels.save(os.path.join(arguments.dump, name + ".png"))

	text = [
		"// Generated by image_webp_fixtures.py: do not edit. Each row is a WebP file (from libwebp's encoder, or the generator's own",
		"// chunk writer for the layouts encoders do not write) and the FNV-1a hash of the R, G, B, A bytes libwebp's decoder reads",
		"// from it.",
		"#pragma once",
		"",
		'#include "stdlib/image_fixtures.hpp"',
		"",
		"namespace jai {",
		"namespace image_fixtures {",
		"",
		"\n\n".join(arrays),
		"",
		"\tinline constexpr fixture k_webp_fixtures[] = {",
		"\n".join(table),
		"\t};",
		"",
		"} // namespace image_fixtures",
		"} // namespace jai",
		"",
	]
	with open(arguments.header, "w", newline="\n") as out:
		out.write("\n".join(text))
	print("%d fixtures -> %s" % (len(rows), arguments.header))


if __name__ == "__main__":
	main()
