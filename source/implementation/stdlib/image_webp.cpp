#ifdef JAISCRIPT_ENABLE_IMAGE

#include <jaiscript/detail/image_codec.hpp>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <utility>

// WebP (RFC 9649) written from that specification: the RIFF container in its simple and extended forms, the lossless VP8L
// bitstream, the ALPH alpha chunk of a lossy image, the EXIF orientation, and the first frame of an animation over a
// transparent canvas. The lossy VP8 bitstream is image_webp_lossy.cpp's.

namespace jai {
namespace image_codec {
namespace webp_detail {

	inline uint32_t little_24(const uint8_t* a_bytes) { return uint32_t {a_bytes[0]} | (uint32_t {a_bytes[1]} << 8) | (uint32_t {a_bytes[2]} << 16); }
	inline uint32_t little_32(const uint8_t* a_bytes) { return little_24(a_bytes) | (uint32_t {a_bytes[3]} << 24); }
	inline bool tagged(const uint8_t* a_tag, const char* a_name) { return std::memcmp(a_tag, a_name, 4) == 0; }

	struct chunk {
		const uint8_t* tag = nullptr;
		const uint8_t* data = nullptr;
		size_t size = 0;
	};

	// The chunk at a_at, moving a_at past it and its pad byte. False at a_end with a_result ok, or with a_result
	// webp_truncated where a chunk does not fit before a_end; a missing pad byte after the last chunk is forgiven.
	bool next_chunk(const uint8_t*& a_at, const uint8_t* a_end, chunk& a_chunk, status& a_result) {
		a_result = status::ok;
		if (a_at == a_end) { return false; }
		if (a_end - a_at < 8) {
			a_result = status::webp_truncated;
			return false;
		}
		const uint32_t size = little_32(a_at + 4);
		if (size > static_cast<size_t>(a_end - a_at) - 8) {
			a_result = status::webp_truncated;
			return false;
		}
		a_chunk = chunk {a_at, a_at + 8, size};
		a_at += 8 + size_t {size};
		if ((size & 1) != 0 && a_at < a_end) { ++a_at; }
		return true;
	}

	// The size a VP8L bitstream's 5-byte header gives: the signature 0x2f, 14 bits each of width and height less one, the
	// alpha hint and a 3-bit version that is 0
	status read_lossless_size(const uint8_t* a_data, size_t a_size, uint32_t& a_width, uint32_t& a_height) {
		if (a_size < 5) { return status::webp_truncated; }
		if (a_data[0] != 0x2f) { return status::webp_bad_lossless; }
		const uint32_t bits = little_32(a_data + 1);
		a_width = (bits & 0x3fff) + 1;
		a_height = ((bits >> 14) & 0x3fff) + 1;
		if ((bits >> 29) != 0) { return status::webp_bad_lossless; }
		return status::ok;
	}

	// Where a file's image is: the canvas, the first frame's place on it, its bitstream and alpha chunks, and the orientation
	// an EXIF chunk records
	struct layout {
		uint32_t canvas_width = 0;
		uint32_t canvas_height = 0;
		uint8_t orientation = 1;
		uint32_t frame_x = 0;
		uint32_t frame_y = 0;
		uint32_t frame_width = 0;
		uint32_t frame_height = 0;
		chunk bitstream;
		bool lossless = false;
		chunk alpha;
	};

	// The bitstream chunk's own size, which must be the frame's
	status check_bitstream(const layout& a_layout) {
		uint32_t width = 0;
		uint32_t height = 0;
		const status result = a_layout.lossless ? read_lossless_size(a_layout.bitstream.data, a_layout.bitstream.size, width, height) :
		                                          read_vp8_size(a_layout.bitstream.data, a_layout.bitstream.size, width, height);
		if (result != status::ok) { return result; }
		if (width != a_layout.frame_width || height != a_layout.frame_height) { return status::webp_bad_frame; }
		return status::ok;
	}

	// The first bitstream chunk in [a_at, a_end) and the alpha chunk before it; chunks after it are not read
	status frame_chunks(const uint8_t* a_at, const uint8_t* a_end, layout& a_layout) {
		chunk each;
		status result = status::ok;
		while (next_chunk(a_at, a_end, each, result)) {
			if (tagged(each.tag, "ALPH")) {
				if (!a_layout.alpha.tag) { a_layout.alpha = each; }
			} else if (tagged(each.tag, "VP8 ") || tagged(each.tag, "VP8L")) {
				a_layout.bitstream = each;
				a_layout.lossless = tagged(each.tag, "VP8L");
				// a lossless bitstream carries its own alpha
				if (a_layout.lossless) { a_layout.alpha = chunk {}; }
				return status::ok;
			}
		}
		return result != status::ok ? result : status::webp_no_image;
	}

	status parse(const uint8_t* a_data, size_t a_size, const limits& a_limits, layout& a_layout) {
		if (a_size < 12 || std::memcmp(a_data, "RIFF", 4) != 0 || std::memcmp(a_data + 8, "WEBP", 4) != 0) {
			return a_size < 12 ? status::webp_truncated : status::not_an_image;
		}
		// the RIFF size counts from offset 8; anything after it is not the file's
		const uint32_t riff_size = little_32(a_data + 4);
		if (riff_size < 12) { return status::webp_bad_container; }
		if (riff_size > a_size - 8) { return status::webp_truncated; }
		const uint8_t* end = a_data + 8 + size_t {riff_size};
		const uint8_t* at = a_data + 12;
		chunk first;
		status result = status::ok;
		if (!next_chunk(at, end, first, result)) { return result != status::ok ? result : status::webp_no_image; }

		if (tagged(first.tag, "VP8 ") || tagged(first.tag, "VP8L")) {
			// the simple formats: one bitstream, which is the canvas
			a_layout.bitstream = first;
			a_layout.lossless = tagged(first.tag, "VP8L");
			result = a_layout.lossless ? read_lossless_size(first.data, first.size, a_layout.canvas_width, a_layout.canvas_height) :
			                             read_vp8_size(first.data, first.size, a_layout.canvas_width, a_layout.canvas_height);
			if (result != status::ok) { return result; }
			if (uint64_t {a_layout.canvas_width} * a_layout.canvas_height > pixel_limit(a_limits)) { return status::too_many_pixels; }
			a_layout.frame_width = a_layout.canvas_width;
			a_layout.frame_height = a_layout.canvas_height;
			return status::ok;
		}
		if (!tagged(first.tag, "VP8X")) { return status::webp_bad_container; }
		if (first.size < 10) { return status::webp_bad_container; }
		// the extended format's header: flags, then the canvas size less one in 24 bits each
		const bool animated = (first.data[0] & 0x02) != 0;
		a_layout.canvas_width = little_24(first.data + 4) + 1;
		a_layout.canvas_height = little_24(first.data + 7) + 1;
		if (uint64_t {a_layout.canvas_width} * a_layout.canvas_height > pixel_limit(a_limits)) { return status::too_many_pixels; }

		bool found = false;
		bool exif_seen = false;
		chunk each;
		while (next_chunk(at, end, each, result)) {
			if (tagged(each.tag, "EXIF")) {
				// metadata may come anywhere; the first EXIF chunk is the file's. Its TIFF header may follow an "Exif\0\0" mark.
				if (!exif_seen) {
					const bool marked = each.size >= 6 && std::memcmp(each.data, "Exif\0\0", 6) == 0;
					a_layout.orientation = marked ? exif_orientation(each.data + 6, each.size - 6) : exif_orientation(each.data, each.size);
					exif_seen = true;
				}
				continue;
			}
			if (found) { continue; }
			if (!animated) {
				if (tagged(each.tag, "ALPH")) {
					if (!a_layout.alpha.tag) { a_layout.alpha = each; }
				} else if (tagged(each.tag, "VP8 ") || tagged(each.tag, "VP8L")) {
					a_layout.bitstream = each;
					a_layout.lossless = tagged(each.tag, "VP8L");
					if (a_layout.lossless) { a_layout.alpha = chunk {}; }
					a_layout.frame_width = a_layout.canvas_width;
					a_layout.frame_height = a_layout.canvas_height;
					found = true;
				}
				continue;
			}
			// an animation's first frame: its place on the canvas (offsets in units of two pixels) and its size; its duration
			// and its blending and disposal flags only matter to the frames after it
			if (!tagged(each.tag, "ANMF")) { continue; }
			if (each.size < 16) { return status::webp_bad_container; }
			a_layout.frame_x = little_24(each.data) * 2;
			a_layout.frame_y = little_24(each.data + 3) * 2;
			a_layout.frame_width = little_24(each.data + 6) + 1;
			a_layout.frame_height = little_24(each.data + 9) + 1;
			if (uint64_t {a_layout.frame_x} + a_layout.frame_width > a_layout.canvas_width ||
			    uint64_t {a_layout.frame_y} + a_layout.frame_height > a_layout.canvas_height) {
				return status::webp_bad_frame;
			}
			const status frame_result = frame_chunks(each.data + 16, each.data + each.size, a_layout);
			if (frame_result != status::ok) { return frame_result == status::webp_no_image ? status::webp_bad_frame : frame_result; }
			found = true;
		}
		// a damaged chunk after the image costs only what it would have said
		if (!found) { return result != status::ok ? result : status::webp_no_image; }
		return check_bitstream(a_layout);
	}

	// The lossless bitstream's bits, least significant first (section 3.3). Bits wanted past the end read as zero and mark the
	// reader overrun, which the decoder checks once a row.
	class bit_reader {
	public:
		bit_reader(const uint8_t* a_data, size_t a_size) : at_(a_data), end_(a_data + a_size), total_(uint64_t {a_size} * 8) {}
		bool overrun() const { return consumed_ > total_; }
		// the next a_count (at most 32) bits, not consumed
		uint32_t peek(int a_count) {
			if (count_ < a_count) { fill(); }
			return static_cast<uint32_t>(buffer_ & ((uint64_t {1} << a_count) - 1));
		}
		void skip(int a_count) {
			buffer_ >>= a_count;
			count_ -= a_count;
			consumed_ += static_cast<uint64_t>(a_count);
		}
		uint32_t read(int a_count) {
			const uint32_t value = peek(a_count);
			skip(a_count);
			return value;
		}

	private:
		void fill() {
			while (count_ <= 56) {
				if (at_ < end_) { buffer_ |= uint64_t {*at_++} << count_; }
				count_ += 8;
			}
		}

		const uint8_t* at_;
		const uint8_t* end_;
		uint64_t total_;
		uint64_t consumed_ = 0;
		uint64_t buffer_ = 0;
		int count_ = 0;
	};

	// A canonical prefix code (section 3.7) over code lengths of at most 15: a table by the next bits for the short codes,
	// the canonical walk for the rest
	class prefix_code {
	public:
		// False unless the lengths make a complete code; one symbol alone is a code of no bits
		bool build(const uint8_t* a_lengths, int a_count) {
			lone_ = -1;
			int counts[16] = {};
			int symbols = 0;
			int last = 0;
			int longest = 0;
			for (int s = 0; s < a_count; ++s) {
				if (a_lengths[s] == 0) { continue; }
				++counts[a_lengths[s]];
				++symbols;
				last = s;
				if (a_lengths[s] > longest) { longest = a_lengths[s]; }
			}
			if (symbols == 0) { return false; }
			if (symbols == 1) {
				lone_ = last;
				return true;
			}
			uint32_t space = 0;
			for (int length = 1; length <= 15; ++length) { space += static_cast<uint32_t>(counts[length]) << (15 - length); }
			if (space != (1u << 15)) { return false; }
			int code = 0;
			int index = 0;
			for (int length = 1; length <= 15; ++length) {
				first_code_[length] = code;
				first_index_[length] = index;
				count_[length] = counts[length];
				code = (code + counts[length]) << 1;
				index += counts[length];
			}
			sorted_.resize(static_cast<size_t>(symbols));
			int next_index[16];
			int next_code[16];
			std::memcpy(next_index, first_index_, sizeof(next_index));
			std::memcpy(next_code, first_code_, sizeof(next_code));
			fast_bits_ = longest < 8 ? longest : 8;
			fast_.assign(size_t {1} << fast_bits_, 0);
			for (int s = 0; s < a_count; ++s) {
				const int length = a_lengths[s];
				if (length == 0) { continue; }
				sorted_[static_cast<size_t>(next_index[length]++)] = static_cast<uint16_t>(s);
				const int symbol_code = next_code[length]++;
				if (length > fast_bits_) { continue; }
				// the code's bits arrive first bit first, so the table is indexed by the code reversed
				int reversed = 0;
				for (int b = 0; b < length; ++b) { reversed |= ((symbol_code >> b) & 1) << (length - 1 - b); }
				for (size_t at = static_cast<size_t>(reversed); at < fast_.size(); at += size_t {1} << length) {
					fast_[at] = static_cast<uint16_t>((length << 12) | s);
				}
			}
			return true;
		}

		int read(bit_reader& a_bits) const {
			if (lone_ >= 0) { return lone_; }
			const uint32_t ahead = a_bits.peek(15);
			const uint16_t entry = fast_[ahead & ((1u << fast_bits_) - 1)];
			if (entry != 0) {
				a_bits.skip(entry >> 12);
				return entry & 0xfff;
			}
			int code = 0;
			for (int length = 1; length <= 15; ++length) {
				code = (code << 1) | static_cast<int>((ahead >> (length - 1)) & 1);
				const int index = code - first_code_[length];
				if (index >= 0 && index < count_[length]) {
					a_bits.skip(length);
					return sorted_[static_cast<size_t>(first_index_[length] + index)];
				}
			}
			// a complete code always matches within 15 bits
			return 0;
		}

	private:
		int lone_ = -1;
		int fast_bits_ = 0;
		// (length << 12) | symbol, 0 where the code is longer than the table
		std::vector<uint16_t> fast_;
		std::vector<uint16_t> sorted_;
		int first_code_[16] = {};
		int first_index_[16] = {};
		int count_[16] = {};
	};

	// green (with the backward reference lengths and the colour cache), red, blue, alpha, distance
	struct code_group {
		prefix_code codes[5];
	};

	// The 120 nearby distance codes (section 3.6.2.2.1): (columns left, rows up)
	inline constexpr int8_t k_distance_map[120][2] = {
		{0, 1}, {1, 0}, {1, 1}, {-1, 1}, {0, 2}, {2, 0}, {1, 2}, {-1, 2}, {2, 1}, {-2, 1}, {2, 2}, {-2, 2}, {0, 3}, {3, 0}, {1, 3},
		{-1, 3}, {3, 1}, {-3, 1}, {2, 3}, {-2, 3}, {3, 2}, {-3, 2}, {0, 4}, {4, 0}, {1, 4}, {-1, 4}, {4, 1}, {-4, 1}, {3, 3}, {-3, 3},
		{2, 4}, {-2, 4}, {4, 2}, {-4, 2}, {0, 5}, {3, 4}, {-3, 4}, {4, 3}, {-4, 3}, {5, 0}, {1, 5}, {-1, 5}, {5, 1}, {-5, 1}, {2, 5},
		{-2, 5}, {5, 2}, {-5, 2}, {4, 4}, {-4, 4}, {3, 5}, {-3, 5}, {5, 3}, {-5, 3}, {0, 6}, {6, 0}, {1, 6}, {-1, 6}, {6, 1}, {-6, 1},
		{2, 6}, {-2, 6}, {6, 2}, {-6, 2}, {4, 5}, {-4, 5}, {5, 4}, {-5, 4}, {3, 6}, {-3, 6}, {6, 3}, {-6, 3}, {0, 7}, {7, 0}, {1, 7},
		{-1, 7}, {5, 5}, {-5, 5}, {7, 1}, {-7, 1}, {4, 6}, {-4, 6}, {6, 4}, {-6, 4}, {2, 7}, {-2, 7}, {7, 2}, {-7, 2}, {3, 7}, {-3, 7},
		{7, 3}, {-7, 3}, {5, 6}, {-5, 6}, {6, 5}, {-6, 5}, {8, 0}, {4, 7}, {-4, 7}, {7, 4}, {-7, 4}, {8, 1}, {8, 2}, {6, 6}, {-6, 6},
		{8, 3}, {5, 7}, {-5, 7}, {7, 5}, {-7, 5}, {8, 4}, {6, 7}, {-6, 7}, {7, 6}, {-7, 6}, {8, 5}, {7, 7}, {-7, 7}, {8, 6}, {8, 7},
	};

	inline constexpr uint8_t k_code_length_order[19] = {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

	enum : int { k_predictor_transform, k_color_transform, k_subtract_green, k_color_indexing };

	inline uint32_t subsample(uint32_t a_size, int a_bits) { return (a_size + (1u << a_bits) - 1) >> a_bits; }

	// Per channel, modulo 256
	inline uint32_t add_pixels(uint32_t a_a, uint32_t a_b) {
		const uint32_t alpha_green = (a_a & 0xff00ff00u) + (a_b & 0xff00ff00u);
		const uint32_t red_blue = (a_a & 0x00ff00ffu) + (a_b & 0x00ff00ffu);
		return (alpha_green & 0xff00ff00u) | (red_blue & 0x00ff00ffu);
	}
	// Per channel, (a + b) / 2 rounded down
	inline uint32_t average(uint32_t a_a, uint32_t a_b) { return (((a_a ^ a_b) & 0xfefefefeu) >> 1) + (a_a & a_b); }
	inline int channel(uint32_t a_pixel, int a_shift) { return static_cast<int>((a_pixel >> a_shift) & 0xff); }
	inline int clamp_255(int a_value) { return a_value < 0 ? 0 : a_value > 255 ? 255 : a_value; }

	// Whichever of left and top is nearer the gradient estimate left + top - top left, by the sum of channel distances
	uint32_t select_nearer(uint32_t a_left, uint32_t a_top, uint32_t a_top_left) {
		int to_left = 0;
		int to_top = 0;
		for (int shift = 0; shift < 32; shift += 8) {
			const int estimate = channel(a_left, shift) + channel(a_top, shift) - channel(a_top_left, shift);
			to_left += std::abs(estimate - channel(a_left, shift));
			to_top += std::abs(estimate - channel(a_top, shift));
		}
		return to_left < to_top ? a_left : a_top;
	}
	uint32_t clamp_add_subtract_full(uint32_t a_a, uint32_t a_b, uint32_t a_c) {
		uint32_t result = 0;
		for (int shift = 0; shift < 32; shift += 8) {
			result |= static_cast<uint32_t>(clamp_255(channel(a_a, shift) + channel(a_b, shift) - channel(a_c, shift))) << shift;
		}
		return result;
	}
	uint32_t clamp_add_subtract_half(uint32_t a_a, uint32_t a_b) {
		uint32_t result = 0;
		for (int shift = 0; shift < 32; shift += 8) {
			const int a = channel(a_a, shift);
			// the division truncates toward zero, as the specification's C does
			result |= static_cast<uint32_t>(clamp_255(a + (a - channel(a_b, shift)) / 2)) << shift;
		}
		return result;
	}

	// Table 2's predictors; modes 14 and 15, which no encoder writes, predict as mode 0 does
	uint32_t predict(int a_mode, uint32_t a_left, uint32_t a_top, uint32_t a_top_right, uint32_t a_top_left) {
		switch (a_mode) {
			case 1: return a_left;
			case 2: return a_top;
			case 3: return a_top_right;
			case 4: return a_top_left;
			case 5: return average(average(a_left, a_top_right), a_top);
			case 6: return average(a_left, a_top_left);
			case 7: return average(a_left, a_top);
			case 8: return average(a_top_left, a_top);
			case 9: return average(a_top, a_top_right);
			case 10: return average(average(a_left, a_top_left), average(a_top, a_top_right));
			case 11: return select_nearer(a_left, a_top, a_top_left);
			case 12: return clamp_add_subtract_full(a_left, a_top, a_top_left);
			case 13: return clamp_add_subtract_half(average(a_left, a_top), a_top_left);
			default: return 0xff000000u;
		}
	}

	struct transform {
		int type = 0;
		int bits = 0;
		// the image's width when the transform was read: what its inverse writes
		uint32_t width = 0;
		std::vector<uint32_t> data;
	};

	class lossless_decoder {
	public:
		lossless_decoder(const uint8_t* a_data, size_t a_size, const work_hook& a_work) : bits_(a_data, a_size), work_(a_work) {}

		// A VP8L chunk's payload: its header, then its image stream, as RGBA
		status decode_chunk(bitmap& a_bitmap) {
			bits_.read(8);
			const uint32_t width = bits_.read(14) + 1;
			const uint32_t height = bits_.read(14) + 1;
			bits_.read(4);
			std::vector<uint32_t> argb;
			if (const status result = image_stream(width, height, argb); result != status::ok) { return result; }
			a_bitmap.width = width;
			a_bitmap.height = height;
			a_bitmap.rgba.resize(argb.size() * 4);
			uint8_t* out = a_bitmap.rgba.data();
			for (const uint32_t pixel : argb) {
				out[0] = static_cast<uint8_t>(pixel >> 16);
				out[1] = static_cast<uint8_t>(pixel >> 8);
				out[2] = static_cast<uint8_t>(pixel);
				out[3] = static_cast<uint8_t>(pixel >> 24);
				out += 4;
			}
			return status::ok;
		}

		// An ALPH chunk's image stream, which has no header: a_width x a_height, the alpha in its green channel
		status decode_alpha(uint32_t a_width, uint32_t a_height, uint8_t* a_out) {
			std::vector<uint32_t> argb;
			if (const status result = image_stream(a_width, a_height, argb); result != status::ok) { return result; }
			for (size_t i = 0; i < argb.size(); ++i) { a_out[i] = static_cast<uint8_t>(argb[i] >> 8); }
			return status::ok;
		}

	private:
		// The transforms, then the image they apply to (section 3.5), inverted last read first
		status image_stream(uint32_t a_width, uint32_t a_height, std::vector<uint32_t>& a_argb) {
			transform transforms[4];
			int count = 0;
			unsigned seen = 0;
			uint32_t width = a_width;
			while (bits_.read(1) != 0) {
				const int type = static_cast<int>(bits_.read(2));
				// each type at most once
				if ((seen & (1u << type)) != 0) { return status::webp_bad_lossless; }
				seen |= 1u << type;
				transform& each = transforms[count++];
				each.type = type;
				each.width = width;
				if (type == k_predictor_transform || type == k_color_transform) {
					each.bits = static_cast<int>(bits_.read(3)) + 2;
					const status result = entropy_coded(subsample(width, each.bits), subsample(a_height, each.bits), false, each.data);
					if (result != status::ok) { return result; }
				} else if (type == k_color_indexing) {
					const uint32_t colors = bits_.read(8) + 1;
					// up to 16 colours pack 2, 4 or 8 pixels to the stored pixel
					each.bits = colors > 16 ? 0 : colors > 4 ? 1 : colors > 2 ? 2 : 3;
					std::vector<uint32_t> table;
					if (const status result = entropy_coded(colors, 1, false, table); result != status::ok) { return result; }
					// each entry is stored as its difference from the one before; indexes past the table are transparent black
					each.data.assign(size_t {1} << (8 >> each.bits), 0);
					each.data[0] = table[0];
					for (size_t i = 1; i < table.size(); ++i) { each.data[i] = add_pixels(table[i], each.data[i - 1]); }
					width = subsample(width, each.bits);
				}
			}
			if (const status result = entropy_coded(width, a_height, true, a_argb); result != status::ok) { return result; }
			for (int i = count - 1; i >= 0; --i) {
				if (const status result = invert(transforms[i], width, a_height, a_argb); result != status::ok) { return result; }
			}
			return status::ok;
		}

		// One prefix code of a_alphabet symbols (section 3.7.2.1)
		status read_code(int a_alphabet, prefix_code& a_code) {
			std::vector<uint8_t> lengths(static_cast<size_t>(a_alphabet < 256 ? 256 : a_alphabet), 0);
			if (bits_.read(1) != 0) {
				// the simple form: one or two symbols of length 1, the first in 1 or 8 bits, the second in 8
				const uint32_t symbols = bits_.read(1) + 1;
				const uint32_t first = bits_.read(bits_.read(1) != 0 ? 8 : 1);
				lengths[first] = 1;
				if (symbols == 2) { lengths[bits_.read(8)] = 1; }
			} else {
				uint8_t length_lengths[19] = {};
				const uint32_t stored = bits_.read(4) + 4;
				for (uint32_t i = 0; i < stored; ++i) { length_lengths[k_code_length_order[i]] = static_cast<uint8_t>(bits_.read(3)); }
				prefix_code length_code;
				if (!length_code.build(length_lengths, 19)) { return status::webp_bad_lossless; }
				// how many length symbols there are, when fewer than the alphabet
				int budget = a_alphabet;
				if (bits_.read(1) != 0) {
					const int width = 2 + 2 * static_cast<int>(bits_.read(3));
					budget = 2 + static_cast<int>(bits_.read(width));
					if (budget > a_alphabet) { return status::webp_bad_lossless; }
				}
				int symbol = 0;
				int previous = 8;
				while (symbol < a_alphabet && budget-- > 0) {
					const int length = length_code.read(bits_);
					if (length < 16) {
						lengths[static_cast<size_t>(symbol++)] = static_cast<uint8_t>(length);
						if (length != 0) { previous = length; }
						continue;
					}
					// 16 repeats the last non-zero length 3 to 6 times; 17 and 18 write 3 to 10 and 11 to 138 zeros
					const int repeat = length == 16 ? 3 + static_cast<int>(bits_.read(2)) : length == 17 ? 3 + static_cast<int>(bits_.read(3)) : 11 + static_cast<int>(bits_.read(7));
					if (symbol + repeat > a_alphabet) { return status::webp_bad_lossless; }
					std::memset(lengths.data() + symbol, length == 16 ? previous : 0, static_cast<size_t>(repeat));
					symbol += repeat;
				}
			}
			if (bits_.overrun()) { return status::webp_truncated; }
			return a_code.build(lengths.data(), a_alphabet) ? status::ok : status::webp_bad_lossless;
		}

		// A length or distance from its prefix code and extra bits (section 3.6.2.2)
		uint32_t prefix_value(int a_code) {
			if (a_code < 4) { return static_cast<uint32_t>(a_code) + 1; }
			const int extra = (a_code - 2) >> 1;
			const uint32_t offset = static_cast<uint32_t>(2 + (a_code & 1)) << extra;
			return offset + bits_.read(extra) + 1;
		}

		// An entropy-coded image (section 3.6): the colour cache, for the main image the meta prefix codes, the prefix code
		// groups, then the pixels as literals, backward references and colour cache hits
		status entropy_coded(uint32_t a_width, uint32_t a_height, bool a_main, std::vector<uint32_t>& a_argb) {
			int cache_bits = 0;
			if (bits_.read(1) != 0) {
				cache_bits = static_cast<int>(bits_.read(4));
				if (cache_bits < 1 || cache_bits > 11) { return status::webp_bad_lossless; }
			}
			const int cache_size = cache_bits != 0 ? 1 << cache_bits : 0;

			// which group of codes each block of pixels takes: only the groups the image names are kept
			int group_bits = 0;
			uint32_t group_width = 0;
			std::vector<uint32_t> group_image;
			std::vector<int> kept;
			size_t group_count = 1;
			size_t kept_count = 1;
			if (a_main && bits_.read(1) != 0) {
				group_bits = static_cast<int>(bits_.read(3)) + 2;
				group_width = subsample(a_width, group_bits);
				if (const status result = entropy_coded(group_width, subsample(a_height, group_bits), false, group_image); result != status::ok) { return result; }
				uint32_t top = 0;
				for (uint32_t& each : group_image) {
					each = (each >> 8) & 0xffff;
					if (each > top) { top = each; }
				}
				group_count = size_t {top} + 1;
				kept.assign(group_count, -1);
				kept_count = 0;
				for (uint32_t& each : group_image) {
					if (kept[each] < 0) { kept[each] = static_cast<int>(kept_count++); }
					each = static_cast<uint32_t>(kept[each]);
				}
			}
			std::vector<code_group> groups(kept_count);
			code_group unused;
			static constexpr int k_alphabets[4] = {256, 256, 256, 40};
			for (size_t g = 0; g < group_count; ++g) {
				code_group& target = kept.empty() ? groups[0] : kept[g] >= 0 ? groups[static_cast<size_t>(kept[g])] : unused;
				if (const status result = read_code(256 + 24 + cache_size, target.codes[0]); result != status::ok) { return result; }
				for (int c = 0; c < 4; ++c) {
					if (const status result = read_code(k_alphabets[c], target.codes[1 + c]); result != status::ok) { return result; }
				}
			}

			const size_t total = size_t {a_width} * a_height;
			a_argb.assign(total, 0);
			std::vector<uint32_t> cache(static_cast<size_t>(cache_size), 0);
			const int cache_shift = 32 - cache_bits;
			size_t at = 0;
			size_t cached = 0;
			uint32_t x = 0;
			uint32_t y = 0;
			while (at < total) {
				const code_group& group = group_image.empty() ? groups[0] : groups[group_image[size_t {y >> group_bits} * group_width + (x >> group_bits)]];
				const int symbol = group.codes[0].read(bits_);
				size_t produced = 1;
				if (symbol < 256) {
					const uint32_t red = static_cast<uint32_t>(group.codes[1].read(bits_));
					const uint32_t blue = static_cast<uint32_t>(group.codes[2].read(bits_));
					const uint32_t alpha = static_cast<uint32_t>(group.codes[3].read(bits_));
					a_argb[at] = (alpha << 24) | (red << 16) | (static_cast<uint32_t>(symbol) << 8) | blue;
				} else if (symbol < 256 + 24) {
					const size_t length = prefix_value(symbol - 256);
					const uint32_t distance_code = prefix_value(group.codes[4].read(bits_));
					// the first 120 codes name nearby pixels; the rest count back in scan order
					int64_t distance = static_cast<int64_t>(distance_code) - 120;
					if (distance_code <= 120) {
						const int8_t* offset = k_distance_map[distance_code - 1];
						distance = offset[0] + int64_t {offset[1]} * a_width;
						if (distance < 1) { distance = 1; }
					}
					if (static_cast<uint64_t>(distance) > at || length > total - at) { return bits_.overrun() ? status::webp_truncated : status::webp_bad_lossless; }
					for (size_t i = 0; i < length; ++i) { a_argb[at + i] = a_argb[at + i - static_cast<size_t>(distance)]; }
					produced = length;
				} else {
					// the cache holds every pixel before this one
					while (cached < at) {
						const uint32_t pixel = a_argb[cached++];
						cache[(0x1e35a7bdu * pixel) >> cache_shift] = pixel;
					}
					a_argb[at] = cache[static_cast<size_t>(symbol - 256 - 24)];
				}
				at += produced;
				if (cache_size != 0) {
					while (cached < at) {
						const uint32_t pixel = a_argb[cached++];
						cache[(0x1e35a7bdu * pixel) >> cache_shift] = pixel;
					}
				}
				x += static_cast<uint32_t>(produced);
				bool new_row = false;
				while (x >= a_width) {
					x -= a_width;
					++y;
					new_row = true;
				}
				// at each new row: whether the data ran out, and the work the row cost
				if (new_row) {
					if (bits_.overrun()) { return status::webp_truncated; }
					if (work_.exhausted(a_width / 4 + 1)) { return status::budget; }
				}
			}
			if (bits_.overrun()) { return status::webp_truncated; }
			return status::ok;
		}

		// A transform's inverse over a_argb, a_width wide (the width after every transform read before it), which a colour
		// indexing transform widens
		status invert(const transform& a_transform, uint32_t& a_width, uint32_t a_height, std::vector<uint32_t>& a_argb) {
			const uint32_t width = a_transform.width;
			switch (a_transform.type) {
				case k_predictor_transform: {
					const uint32_t blocks_wide = subsample(width, a_transform.bits);
					for (uint32_t y = 0; y < a_height; ++y) {
						if (work_.exhausted(width / 4 + 1)) { return status::budget; }
						uint32_t* row = a_argb.data() + size_t {y} * width;
						const uint32_t* const row_above = y == 0 ? nullptr : row - width;
						for (uint32_t x = 0; x < width; ++x) {
							uint32_t prediction;
							if (y == 0) {
								prediction = x == 0 ? 0xff000000u : row[x - 1];
							} else if (x == 0) {
								prediction = row_above[0];
							} else {
								const uint32_t mode = (a_transform.data[size_t {y >> a_transform.bits} * blocks_wide + (x >> a_transform.bits)] >> 8) & 0xf;
								// above-right of the last column is this row's first pixel, as the image lies in memory
								const uint32_t* above = row_above + x;
								prediction = predict(static_cast<int>(mode), row[x - 1], above[0], above[1], above[-1]);
							}
							row[x] = add_pixels(row[x], prediction);
						}
					}
					return status::ok;
				}
				case k_color_transform: {
					const uint32_t blocks_wide = subsample(width, a_transform.bits);
					// the deltas are 3.5 fixed point products of signed bytes
					auto delta = [](uint32_t a_multiplier, uint32_t a_color) { return (static_cast<int>(static_cast<int8_t>(a_multiplier)) * static_cast<int8_t>(a_color)) >> 5; };
					for (uint32_t y = 0; y < a_height; ++y) {
						if (work_.exhausted(width / 4 + 1)) { return status::budget; }
						uint32_t* row = a_argb.data() + size_t {y} * width;
						for (uint32_t x = 0; x < width; ++x) {
							const uint32_t element = a_transform.data[size_t {y >> a_transform.bits} * blocks_wide + (x >> a_transform.bits)];
							const uint32_t pixel = row[x];
							const uint32_t green = (pixel >> 8) & 0xff;
							const int red = (static_cast<int>((pixel >> 16) & 0xff) + delta(element, green)) & 0xff;
							const int blue = (static_cast<int>(pixel & 0xff) + delta(element >> 8, green) + delta(element >> 16, static_cast<uint32_t>(red))) & 0xff;
							row[x] = (pixel & 0xff00ff00u) | (static_cast<uint32_t>(red) << 16) | static_cast<uint32_t>(blue);
						}
					}
					return status::ok;
				}
				case k_subtract_green:
					for (uint32_t& pixel : a_argb) {
						const uint32_t green = (pixel >> 8) & 0xff;
						pixel = (pixel & 0xff00ff00u) | ((((pixel >> 16) + green) & 0xff) << 16) | ((pixel + green) & 0xff);
					}
					return status::ok;
				default: {
					// colour indexing: each index (in green, packed several to a pixel) becomes its colour
					const uint32_t packed_width = a_width;
					const int per_pixel = 8 >> a_transform.bits;
					const uint32_t mask = (1u << per_pixel) - 1;
					std::vector<uint32_t> out(size_t {width} * a_height);
					for (uint32_t y = 0; y < a_height; ++y) {
						if (work_.exhausted(width / 4 + 1)) { return status::budget; }
						const uint32_t* in = a_argb.data() + size_t {y} * packed_width;
						uint32_t* row = out.data() + size_t {y} * width;
						for (uint32_t x = 0; x < width; ++x) {
							const uint32_t packed = (in[x >> a_transform.bits] >> 8) & 0xff;
							const uint32_t index = a_transform.bits == 0 ? packed : (packed >> ((x & ((1u << a_transform.bits) - 1)) * per_pixel)) & mask;
							row[x] = a_transform.data[index];
						}
					}
					a_argb = std::move(out);
					a_width = width;
					return status::ok;
				}
			}
		}

		bit_reader bits_;
		const work_hook& work_;
	};

	// An ALPH chunk's alpha (section 2.7.1.2) into a_bitmap: raw or lossless, then unfiltered
	status decode_alpha(const chunk& a_chunk, const work_hook& a_work, bitmap& a_bitmap) {
		if (a_chunk.size < 1) { return status::webp_bad_alpha; }
		const uint8_t flags = a_chunk.data[0];
		const int compression = flags & 3;
		const int filter = (flags >> 2) & 3;
		const uint32_t width = a_bitmap.width;
		const uint32_t height = a_bitmap.height;
		const size_t total = size_t {width} * height;
		std::vector<uint8_t> alpha(total);
		if (compression == 0) {
			if (a_chunk.size - 1 < total) { return status::webp_bad_alpha; }
			std::memcpy(alpha.data(), a_chunk.data + 1, total);
		} else if (compression == 1) {
			lossless_decoder decoder(a_chunk.data + 1, a_chunk.size - 1, a_work);
			const status result = decoder.decode_alpha(width, height, alpha.data());
			if (result == status::budget || result == status::out_of_memory) { return result; }
			if (result != status::ok) { return status::webp_bad_alpha; }
		} else {
			return status::webp_bad_alpha;
		}
		// the filters predict from the left, from above, or by the gradient; the first row from the left, the first column
		// from above, and the first pixel from 0
		if (filter != 0) {
			for (uint32_t y = 0; y < height; ++y) {
				uint8_t* row = alpha.data() + size_t {y} * width;
				const uint8_t* const row_above = y == 0 ? nullptr : row - width;
				for (uint32_t x = 0; x < width; ++x) {
					int prediction;
					if (y == 0) {
						prediction = x == 0 ? 0 : row[x - 1];
					} else if (x == 0) {
						prediction = row_above[0];
					} else {
						const uint8_t* above = row_above + x;
						prediction = filter == 1 ? row[x - 1] : filter == 2 ? above[0] : clamp_255(row[x - 1] + above[0] - above[-1]);
					}
					row[x] = static_cast<uint8_t>(row[x] + prediction);
				}
			}
		}
		for (size_t i = 0; i < total; ++i) { a_bitmap.rgba[i * 4 + 3] = alpha[i]; }
		return status::ok;
	}

	status decode(const uint8_t* a_data, size_t a_size, const limits& a_limits, const work_hook& a_work, header& a_header, bitmap& a_bitmap) {
		layout image;
		if (const status result = parse(a_data, a_size, a_limits, image); result != status::ok) { return result; }
		a_header.kind = format::webp;
		a_header.width = image.canvas_width;
		a_header.height = image.canvas_height;
		a_header.orientation = image.orientation;

		bitmap frame;
		if (image.lossless) {
			auto decoder = std::make_unique<lossless_decoder>(image.bitstream.data, image.bitstream.size, a_work);
			if (const status result = decoder->decode_chunk(frame); result != status::ok) { return result; }
		} else {
			if (const status result = decode_vp8(image.bitstream.data, image.bitstream.size, a_work, frame); result != status::ok) { return result; }
			if (image.alpha.tag) {
				if (const status result = decode_alpha(image.alpha, a_work, frame); result != status::ok) { return result; }
			}
		}
		if (frame.width != image.frame_width || frame.height != image.frame_height) { return status::webp_bad_frame; }
		if (image.frame_width == image.canvas_width && image.frame_height == image.canvas_height) {
			a_bitmap = std::move(frame);
			return status::ok;
		}
		// the first frame on a transparent canvas, its pixels as decoded: there is nothing under it to blend with
		a_bitmap.width = image.canvas_width;
		a_bitmap.height = image.canvas_height;
		a_bitmap.rgba.assign(size_t {image.canvas_width} * image.canvas_height * 4, 0);
		for (uint32_t y = 0; y < image.frame_height; ++y) {
			const uint8_t* in = frame.rgba.data() + size_t {y} * image.frame_width * 4;
			uint8_t* out = a_bitmap.rgba.data() + (size_t {image.frame_y + y} * image.canvas_width + image.frame_x) * 4;
			std::memcpy(out, in, size_t {image.frame_width} * 4);
		}
		return status::ok;
	}

} // namespace webp_detail

	status read_webp_header(const uint8_t* a_data, size_t a_size, const limits& a_limits, header& a_header) {
		webp_detail::layout image;
		if (const status result = webp_detail::parse(a_data, a_size, a_limits, image); result != status::ok) { return result; }
		a_header.kind = format::webp;
		a_header.width = image.canvas_width;
		a_header.height = image.canvas_height;
		a_header.orientation = image.orientation;
		return status::ok;
	}

	status decode_webp(const uint8_t* a_data, size_t a_size, const limits& a_limits, const work_hook& a_work, header& a_header, bitmap& a_bitmap) {
		try {
			return webp_detail::decode(a_data, a_size, a_limits, a_work, a_header, a_bitmap);
		} catch (const std::bad_alloc&) {
			return status::out_of_memory;
		} catch (const std::length_error&) {
			return status::out_of_memory;
		}
	}

} // namespace image_codec
} // namespace jai

#endif
