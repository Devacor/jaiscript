#ifdef JAISCRIPT_ENABLE_IMAGE

#include <jaiscript/detail/image_codec.hpp>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>

// VP8 key frames (RFC 6386), the lossy half of WebP, written from that specification: the boolean decoder, the frame header,
// intra prediction, the inverse Walsh-Hadamard and DCT, the normal and simple loop filters, and Rec. 601 Y'CbCr to RGB with
// bilinear ("fancy") chroma upsampling, the conversion WebP's own decoder and browsers show.

namespace jai {
namespace image_codec {
namespace vp8_detail {

	// The tables are RFC 6386's: the coefficient scan order and bands (section 13), the extra-bit probabilities of the
	// large token categories (13.2), the key frame mode probabilities (11.2 to 11.5), the dequantization steps (14.1), and
	// the default and update probabilities of the coefficient tokens (13.4, 13.5)

	inline constexpr uint8_t k_zigzag[16] = {0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15};
	// one past the last position too, so the token after the sixteenth looks up a band that exists
	inline constexpr uint8_t k_band[17] = {0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 0};

	inline constexpr uint8_t k_category3[] = {173, 148, 140, 0};
	inline constexpr uint8_t k_category4[] = {176, 155, 140, 135, 0};
	inline constexpr uint8_t k_category5[] = {180, 157, 141, 134, 130, 0};
	inline constexpr uint8_t k_category6[] = {254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129, 0};
	inline constexpr const uint8_t* k_categories[4] = {k_category3, k_category4, k_category5, k_category6};

	// the whole-macroblock modes, luma and chroma alike, and the subblock modes, in the RFC's order
	enum : int { k_dc_pred, k_v_pred, k_h_pred, k_tm_pred, k_b_pred };
	enum : int { k_b_dc_pred, k_b_tm_pred, k_b_ve_pred, k_b_he_pred, k_b_ld_pred, k_b_rd_pred, k_b_vr_pred, k_b_vl_pred, k_b_hd_pred, k_b_hu_pred };

	// the trees as RFC 6386 writes them: a positive entry is the index of the next pair, a leaf is the negated value
	inline constexpr int8_t k_kf_ymode_tree[8] = {-k_b_pred, 2, 4, 6, -k_dc_pred, -k_v_pred, -k_h_pred, -k_tm_pred};
	inline constexpr uint8_t k_kf_ymode_probability[4] = {145, 156, 163, 128};
	inline constexpr int8_t k_uv_mode_tree[6] = {-k_dc_pred, 2, -k_v_pred, 4, -k_h_pred, -k_tm_pred};
	inline constexpr uint8_t k_kf_uv_mode_probability[3] = {142, 114, 183};
	inline constexpr int8_t k_bmode_tree[18] = {-k_b_dc_pred, 2, -k_b_tm_pred, 4, -k_b_ve_pred, 6, 8, 12, -k_b_he_pred, 10, -k_b_rd_pred,
	                                            -k_b_vr_pred, -k_b_ld_pred, 14, -k_b_vl_pred, 16, -k_b_hd_pred, -k_b_hu_pred};
	inline constexpr int8_t k_segment_tree[6] = {2, 4, -0, -1, -2, -3};

	// by the mode of the subblock above, then of the subblock to the left
	inline constexpr uint8_t k_kf_bmode[10][10][9] = {
		{{231, 120, 48, 89, 115, 113, 120, 152, 112}, {152, 179, 64, 126, 170, 118, 46, 70, 95}, {175, 69, 143, 80, 85, 82, 72, 155, 103}, {56, 58, 10, 171, 218, 189, 17, 13, 152}, {144, 71, 10, 38, 171, 213, 144, 34, 26}, {114, 26, 17, 163, 44, 195, 21, 10, 173}, {121, 24, 80, 195, 26, 62, 44, 64, 85}, {170, 46, 55, 19, 136, 160, 33, 206, 71}, {63, 20, 8, 114, 114, 208, 12, 9, 226}, {81, 40, 11, 96, 182, 84, 29, 16, 36}},
		{{134, 183, 89, 137, 98, 101, 106, 165, 148}, {72, 187, 100, 130, 157, 111, 32, 75, 80}, {66, 102, 167, 99, 74, 62, 40, 234, 128}, {41, 53, 9, 178, 241, 141, 26, 8, 107}, {104, 79, 12, 27, 217, 255, 87, 17, 7}, {74, 43, 26, 146, 73, 166, 49, 23, 157}, {65, 38, 105, 160, 51, 52, 31, 115, 128}, {87, 68, 71, 44, 114, 51, 15, 186, 23}, {47, 41, 14, 110, 182, 183, 21, 17, 194}, {66, 45, 25, 102, 197, 189, 23, 18, 22}},
		{{88, 88, 147, 150, 42, 46, 45, 196, 205}, {43, 97, 183, 117, 85, 38, 35, 179, 61}, {39, 53, 200, 87, 26, 21, 43, 232, 171}, {56, 34, 51, 104, 114, 102, 29, 93, 77}, {107, 54, 32, 26, 51, 1, 81, 43, 31}, {39, 28, 85, 171, 58, 165, 90, 98, 64}, {34, 22, 116, 206, 23, 34, 43, 166, 73}, {68, 25, 106, 22, 64, 171, 36, 225, 114}, {34, 19, 21, 102, 132, 188, 16, 76, 124}, {62, 18, 78, 95, 85, 57, 50, 48, 51}},
		{{193, 101, 35, 159, 215, 111, 89, 46, 111}, {60, 148, 31, 172, 219, 228, 21, 18, 111}, {112, 113, 77, 85, 179, 255, 38, 120, 114}, {40, 42, 1, 196, 245, 209, 10, 25, 109}, {100, 80, 8, 43, 154, 1, 51, 26, 71}, {88, 43, 29, 140, 166, 213, 37, 43, 154}, {61, 63, 30, 155, 67, 45, 68, 1, 209}, {142, 78, 78, 16, 255, 128, 34, 197, 171}, {41, 40, 5, 102, 211, 183, 4, 1, 221}, {51, 50, 17, 168, 209, 192, 23, 25, 82}},
		{{125, 98, 42, 88, 104, 85, 117, 175, 82}, {95, 84, 53, 89, 128, 100, 113, 101, 45}, {75, 79, 123, 47, 51, 128, 81, 171, 1}, {57, 17, 5, 71, 102, 57, 53, 41, 49}, {115, 21, 2, 10, 102, 255, 166, 23, 6}, {38, 33, 13, 121, 57, 73, 26, 1, 85}, {41, 10, 67, 138, 77, 110, 90, 47, 114}, {101, 29, 16, 10, 85, 128, 101, 196, 26}, {57, 18, 10, 102, 102, 213, 34, 20, 43}, {117, 20, 15, 36, 163, 128, 68, 1, 26}},
		{{138, 31, 36, 171, 27, 166, 38, 44, 229}, {67, 87, 58, 169, 82, 115, 26, 59, 179}, {63, 59, 90, 180, 59, 166, 93, 73, 154}, {40, 40, 21, 116, 143, 209, 34, 39, 175}, {57, 46, 22, 24, 128, 1, 54, 17, 37}, {47, 15, 16, 183, 34, 223, 49, 45, 183}, {46, 17, 33, 183, 6, 98, 15, 32, 183}, {65, 32, 73, 115, 28, 128, 23, 128, 205}, {40, 3, 9, 115, 51, 192, 18, 6, 223}, {87, 37, 9, 115, 59, 77, 64, 21, 47}},
		{{104, 55, 44, 218, 9, 54, 53, 130, 226}, {64, 90, 70, 205, 40, 41, 23, 26, 57}, {54, 57, 112, 184, 5, 41, 38, 166, 213}, {30, 34, 26, 133, 152, 116, 10, 32, 134}, {75, 32, 12, 51, 192, 255, 160, 43, 51}, {39, 19, 53, 221, 26, 114, 32, 73, 255}, {31, 9, 65, 234, 2, 15, 1, 118, 73}, {88, 31, 35, 67, 102, 85, 55, 186, 85}, {56, 21, 23, 111, 59, 205, 45, 37, 192}, {55, 38, 70, 124, 73, 102, 1, 34, 98}},
		{{102, 61, 71, 37, 34, 53, 31, 243, 192}, {69, 60, 71, 38, 73, 119, 28, 222, 37}, {68, 45, 128, 34, 1, 47, 11, 245, 171}, {62, 17, 19, 70, 146, 85, 55, 62, 70}, {75, 15, 9, 9, 64, 255, 184, 119, 16}, {37, 43, 37, 154, 100, 163, 85, 160, 1}, {63, 9, 92, 136, 28, 64, 32, 201, 85}, {86, 6, 28, 5, 64, 255, 25, 248, 1}, {56, 8, 17, 132, 137, 255, 55, 116, 128}, {58, 15, 20, 82, 135, 57, 26, 121, 40}},
		{{164, 50, 31, 137, 154, 133, 25, 35, 218}, {51, 103, 44, 131, 131, 123, 31, 6, 158}, {86, 40, 64, 135, 148, 224, 45, 183, 128}, {22, 26, 17, 131, 240, 154, 14, 1, 209}, {83, 12, 13, 54, 192, 255, 68, 47, 28}, {45, 16, 21, 91, 64, 222, 7, 1, 197}, {56, 21, 39, 155, 60, 138, 23, 102, 213}, {85, 26, 85, 85, 128, 128, 32, 146, 171}, {18, 11, 7, 63, 144, 171, 4, 4, 246}, {35, 27, 10, 146, 174, 171, 12, 26, 128}},
		{{190, 80, 35, 99, 180, 80, 126, 54, 45}, {85, 126, 47, 87, 176, 51, 41, 20, 32}, {101, 75, 128, 139, 118, 146, 116, 128, 85}, {56, 41, 15, 176, 236, 85, 37, 9, 62}, {146, 36, 19, 30, 171, 255, 97, 27, 20}, {71, 30, 17, 119, 118, 255, 17, 18, 138}, {101, 38, 60, 138, 55, 70, 43, 26, 142}, {138, 45, 61, 62, 219, 1, 81, 188, 64}, {32, 41, 20, 117, 151, 142, 20, 21, 163}, {112, 19, 12, 61, 195, 128, 48, 4, 24}},
	};

	inline constexpr int16_t k_dc_quant[128] = {
		4, 5, 6, 7, 8, 9, 10, 10, 11, 12, 13, 14, 15, 16, 17, 17,
		18, 19, 20, 20, 21, 21, 22, 22, 23, 23, 24, 25, 25, 26, 27, 28,
		29, 30, 31, 32, 33, 34, 35, 36, 37, 37, 38, 39, 40, 41, 42, 43,
		44, 45, 46, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58,
		59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74,
		75, 76, 76, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 87, 88, 89,
		91, 93, 95, 96, 98, 100, 101, 102, 104, 106, 108, 110, 112, 114, 116, 118,
		122, 124, 126, 128, 130, 132, 134, 136, 138, 140, 143, 145, 148, 151, 154, 157
	};
	inline constexpr int16_t k_ac_quant[128] = {
		4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19,
		20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35,
		36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50, 51,
		52, 53, 54, 55, 56, 57, 58, 60, 62, 64, 66, 68, 70, 72, 74, 76,
		78, 80, 82, 84, 86, 88, 90, 92, 94, 96, 98, 100, 102, 104, 106, 108,
		110, 112, 114, 116, 119, 122, 125, 128, 131, 134, 137, 140, 143, 146, 149, 152,
		155, 158, 161, 164, 167, 170, 173, 177, 181, 185, 189, 193, 197, 201, 205, 209,
		213, 217, 221, 225, 229, 234, 239, 245, 249, 254, 259, 264, 269, 274, 279, 284
	};

	// by block type (0: luma after a Y2 block, 1: Y2, 2: chroma, 3: luma with its own DC), band, context and tree branch
	inline constexpr uint8_t k_coefficient_update[4][8][3][11] = {
		{
			{{255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{176, 246, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {223, 241, 252, 255, 255, 255, 255, 255, 255, 255, 255}, {249, 253, 253, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 244, 252, 255, 255, 255, 255, 255, 255, 255, 255}, {234, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {253, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 246, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {239, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {254, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 248, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {251, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {251, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {254, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 254, 253, 255, 254, 255, 255, 255, 255, 255, 255}, {250, 255, 254, 255, 254, 255, 255, 255, 255, 255, 255}, {254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
		},
		{
			{{217, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {225, 252, 241, 253, 255, 255, 254, 255, 255, 255, 255}, {234, 250, 241, 250, 253, 255, 253, 254, 255, 255, 255}},
			{{255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {223, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {238, 253, 254, 254, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 248, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {249, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 253, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {247, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {252, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {253, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 254, 253, 255, 255, 255, 255, 255, 255, 255, 255}, {250, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
		},
		{
			{{186, 251, 250, 255, 255, 255, 255, 255, 255, 255, 255}, {234, 251, 244, 254, 255, 255, 255, 255, 255, 255, 255}, {251, 251, 243, 253, 254, 255, 254, 255, 255, 255, 255}},
			{{255, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {236, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {251, 253, 253, 254, 254, 255, 255, 255, 255, 255, 255}},
			{{255, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {254, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {254, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
		},
		{
			{{248, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {250, 254, 252, 254, 255, 255, 255, 255, 255, 255, 255}, {248, 254, 249, 253, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 253, 253, 255, 255, 255, 255, 255, 255, 255, 255}, {246, 253, 253, 255, 255, 255, 255, 255, 255, 255, 255}, {252, 254, 251, 254, 254, 255, 255, 255, 255, 255, 255}},
			{{255, 254, 252, 255, 255, 255, 255, 255, 255, 255, 255}, {248, 254, 253, 255, 255, 255, 255, 255, 255, 255, 255}, {253, 255, 254, 254, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 251, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {245, 251, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {253, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 251, 253, 255, 255, 255, 255, 255, 255, 255, 255}, {252, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 252, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {249, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 255, 253, 255, 255, 255, 255, 255, 255, 255, 255}, {250, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
			{{255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}, {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255}},
		},
	};

	inline constexpr uint8_t k_coefficient_default[4][8][3][11] = {
		{
			{{128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128}, {128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128}, {128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128}},
			{{253, 136, 254, 255, 228, 219, 128, 128, 128, 128, 128}, {189, 129, 242, 255, 227, 213, 255, 219, 128, 128, 128}, {106, 126, 227, 252, 214, 209, 255, 255, 128, 128, 128}},
			{{1, 98, 248, 255, 236, 226, 255, 255, 128, 128, 128}, {181, 133, 238, 254, 221, 234, 255, 154, 128, 128, 128}, {78, 134, 202, 247, 198, 180, 255, 219, 128, 128, 128}},
			{{1, 185, 249, 255, 243, 255, 128, 128, 128, 128, 128}, {184, 150, 247, 255, 236, 224, 128, 128, 128, 128, 128}, {77, 110, 216, 255, 236, 230, 128, 128, 128, 128, 128}},
			{{1, 101, 251, 255, 241, 255, 128, 128, 128, 128, 128}, {170, 139, 241, 252, 236, 209, 255, 255, 128, 128, 128}, {37, 116, 196, 243, 228, 255, 255, 255, 128, 128, 128}},
			{{1, 204, 254, 255, 245, 255, 128, 128, 128, 128, 128}, {207, 160, 250, 255, 238, 128, 128, 128, 128, 128, 128}, {102, 103, 231, 255, 211, 171, 128, 128, 128, 128, 128}},
			{{1, 152, 252, 255, 240, 255, 128, 128, 128, 128, 128}, {177, 135, 243, 255, 234, 225, 128, 128, 128, 128, 128}, {80, 129, 211, 255, 194, 224, 128, 128, 128, 128, 128}},
			{{1, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128}, {246, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128}, {255, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128}},
		},
		{
			{{198, 35, 237, 223, 193, 187, 162, 160, 145, 155, 62}, {131, 45, 198, 221, 172, 176, 220, 157, 252, 221, 1}, {68, 47, 146, 208, 149, 167, 221, 162, 255, 223, 128}},
			{{1, 149, 241, 255, 221, 224, 255, 255, 128, 128, 128}, {184, 141, 234, 253, 222, 220, 255, 199, 128, 128, 128}, {81, 99, 181, 242, 176, 190, 249, 202, 255, 255, 128}},
			{{1, 129, 232, 253, 214, 197, 242, 196, 255, 255, 128}, {99, 121, 210, 250, 201, 198, 255, 202, 128, 128, 128}, {23, 91, 163, 242, 170, 187, 247, 210, 255, 255, 128}},
			{{1, 200, 246, 255, 234, 255, 128, 128, 128, 128, 128}, {109, 178, 241, 255, 231, 245, 255, 255, 128, 128, 128}, {44, 130, 201, 253, 205, 192, 255, 255, 128, 128, 128}},
			{{1, 132, 239, 251, 219, 209, 255, 165, 128, 128, 128}, {94, 136, 225, 251, 218, 190, 255, 255, 128, 128, 128}, {22, 100, 174, 245, 186, 161, 255, 199, 128, 128, 128}},
			{{1, 182, 249, 255, 232, 235, 128, 128, 128, 128, 128}, {124, 143, 241, 255, 227, 234, 128, 128, 128, 128, 128}, {35, 77, 181, 251, 193, 211, 255, 205, 128, 128, 128}},
			{{1, 157, 247, 255, 236, 231, 255, 255, 128, 128, 128}, {121, 141, 235, 255, 225, 227, 255, 255, 128, 128, 128}, {45, 99, 188, 251, 195, 217, 255, 224, 128, 128, 128}},
			{{1, 1, 251, 255, 213, 255, 128, 128, 128, 128, 128}, {203, 1, 248, 255, 255, 128, 128, 128, 128, 128, 128}, {137, 1, 177, 255, 224, 255, 128, 128, 128, 128, 128}},
		},
		{
			{{253, 9, 248, 251, 207, 208, 255, 192, 128, 128, 128}, {175, 13, 224, 243, 193, 185, 249, 198, 255, 255, 128}, {73, 17, 171, 221, 161, 179, 236, 167, 255, 234, 128}},
			{{1, 95, 247, 253, 212, 183, 255, 255, 128, 128, 128}, {239, 90, 244, 250, 211, 209, 255, 255, 128, 128, 128}, {155, 77, 195, 248, 188, 195, 255, 255, 128, 128, 128}},
			{{1, 24, 239, 251, 218, 219, 255, 205, 128, 128, 128}, {201, 51, 219, 255, 196, 186, 128, 128, 128, 128, 128}, {69, 46, 190, 239, 201, 218, 255, 228, 128, 128, 128}},
			{{1, 191, 251, 255, 255, 128, 128, 128, 128, 128, 128}, {223, 165, 249, 255, 213, 255, 128, 128, 128, 128, 128}, {141, 124, 248, 255, 255, 128, 128, 128, 128, 128, 128}},
			{{1, 16, 248, 255, 255, 128, 128, 128, 128, 128, 128}, {190, 36, 230, 255, 236, 255, 128, 128, 128, 128, 128}, {149, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128}},
			{{1, 226, 255, 128, 128, 128, 128, 128, 128, 128, 128}, {247, 192, 255, 128, 128, 128, 128, 128, 128, 128, 128}, {240, 128, 255, 128, 128, 128, 128, 128, 128, 128, 128}},
			{{1, 134, 252, 255, 255, 128, 128, 128, 128, 128, 128}, {213, 62, 250, 255, 255, 128, 128, 128, 128, 128, 128}, {55, 93, 255, 128, 128, 128, 128, 128, 128, 128, 128}},
			{{128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128}, {128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128}, {128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128}},
		},
		{
			{{202, 24, 213, 235, 186, 191, 220, 160, 240, 175, 255}, {126, 38, 182, 232, 169, 184, 228, 174, 255, 187, 128}, {61, 46, 138, 219, 151, 178, 240, 170, 255, 216, 128}},
			{{1, 112, 230, 250, 199, 191, 247, 159, 255, 255, 128}, {166, 109, 228, 252, 211, 215, 255, 174, 128, 128, 128}, {39, 77, 162, 232, 172, 180, 245, 178, 255, 255, 128}},
			{{1, 52, 220, 246, 198, 199, 249, 220, 255, 255, 128}, {124, 74, 191, 243, 183, 193, 250, 221, 255, 255, 128}, {24, 71, 130, 219, 154, 170, 243, 182, 255, 255, 128}},
			{{1, 182, 225, 249, 219, 240, 255, 224, 128, 128, 128}, {149, 150, 226, 252, 216, 205, 255, 171, 128, 128, 128}, {28, 108, 170, 242, 183, 194, 254, 223, 255, 255, 128}},
			{{1, 81, 230, 252, 204, 203, 255, 192, 128, 128, 128}, {123, 102, 209, 247, 188, 196, 255, 233, 128, 128, 128}, {20, 95, 153, 243, 164, 173, 255, 203, 128, 128, 128}},
			{{1, 222, 248, 255, 216, 213, 128, 128, 128, 128, 128}, {168, 175, 246, 252, 235, 205, 255, 255, 128, 128, 128}, {47, 116, 215, 255, 211, 212, 255, 255, 128, 128, 128}},
			{{1, 121, 236, 253, 212, 214, 255, 255, 128, 128, 128}, {141, 84, 213, 252, 201, 202, 255, 219, 128, 128, 128}, {42, 80, 160, 240, 162, 185, 255, 205, 128, 128, 128}},
			{{1, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128}, {244, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128}, {238, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128}},
		},
	};

	inline int clamp_255(int a_value) { return a_value < 0 ? 0 : a_value > 255 ? 255 : a_value; }

	// RFC 6386 section 7: the boolean entropy decoder over one partition. Bytes are read only as the window needs them, and the
	// first byte wanted past the end reads as zero and marks the partition overrun, which fails the frame.
	class bool_decoder {
	public:
		void start(const uint8_t* a_data, size_t a_size) {
			at_ = a_data;
			end_ = a_data + a_size;
			value_ = 0;
			bits_ = -8;
			range_ = 255;
			overrun_ = false;
		}
		bool overrun() const { return overrun_; }

		int bit(int a_probability) {
			if (bits_ < 0) {
				value_ = (value_ << 8) | next_byte();
				bits_ += 8;
			}
			// the split point of the range at this probability; the 8-bit window of the value above it is a one
			const uint32_t split = 1 + (((range_ - 1) * static_cast<uint32_t>(a_probability)) >> 8);
			const uint32_t window = value_ >> bits_;
			int result;
			if (window >= split) {
				result = 1;
				range_ -= split;
				value_ -= split << bits_;
			} else {
				result = 0;
				range_ = split;
			}
			while (range_ < 128) {
				range_ <<= 1;
				--bits_;
			}
			return result;
		}
		// an unsigned literal of a_bits, most significant first, each at probability one half
		int literal(int a_bits) {
			int result = 0;
			while (a_bits-- > 0) { result = (result << 1) | bit(128); }
			return result;
		}
		// a magnitude of a_bits, then its sign
		int signed_literal(int a_bits) {
			const int magnitude = literal(a_bits);
			return bit(128) ? -magnitude : magnitude;
		}
		int tree(const int8_t* a_tree, const uint8_t* a_probabilities) {
			int at = 0;
			while ((at = a_tree[at + bit(a_probabilities[at >> 1])]) > 0) {}
			return -at;
		}

	private:
		uint32_t next_byte() {
			if (at_ < end_) { return *at_++; }
			overrun_ = true;
			return 0;
		}

		const uint8_t* at_ = nullptr;
		const uint8_t* end_ = nullptr;
		// the unread bits: the window is the 8 bits above the lowest bits_ of them
		uint32_t value_ = 0;
		int bits_ = -8;
		uint32_t range_ = 255;
		bool overrun_ = false;
	};

	// The dequantization factors of one segment: [0] for the DC coefficient, [1] for the others
	struct quantizer {
		int y1[2] = {};
		int y2[2] = {};
		int uv[2] = {};
	};

	// What the loop filter does to the macroblocks of one segment and kind (section 15.4): no filtering where limit is 0
	struct filter_strength {
		int limit = 0;
		int interior = 0;
		int high_edge_variance = 0;
	};

	// The frame size and first partition a 'VP8 ' chunk's 10-byte uncompressed chunk names (sections 9.1, 19.1)
	status read_frame_tag(const uint8_t* a_data, size_t a_size, uint32_t& a_width, uint32_t& a_height, size_t& a_first_size) {
		if (a_size < 10) { return status::webp_truncated; }
		const uint32_t tag = uint32_t {a_data[0]} | (uint32_t {a_data[1]} << 8) | (uint32_t {a_data[2]} << 16);
		// a key frame (bit 0 clear), of profile 0 to 3, meant to be shown: WebP holds exactly one such frame
		if ((tag & 1) != 0 || ((tag >> 1) & 7) > 3 || ((tag >> 4) & 1) == 0) { return status::webp_bad_lossy; }
		if (a_data[3] != 0x9d || a_data[4] != 0x01 || a_data[5] != 0x2a) { return status::webp_bad_lossy; }
		// 14 bits of size; the top two bits are an upscaling hint for display, which a decoder leaves alone
		a_width = (uint32_t {a_data[6]} | (uint32_t {a_data[7]} << 8)) & 0x3fff;
		a_height = (uint32_t {a_data[8]} | (uint32_t {a_data[9]} << 8)) & 0x3fff;
		if (a_width == 0 || a_height == 0) { return status::webp_bad_lossy; }
		a_first_size = tag >> 5;
		if (a_first_size > a_size - 10) { return status::webp_truncated; }
		return status::ok;
	}

	class decoder {
	public:
		status decode(const uint8_t* a_data, size_t a_size, const work_hook& a_work, bitmap& a_bitmap) {
			size_t first_size = 0;
			if (const status result = read_frame_tag(a_data, a_size, width_, height_, first_size); result != status::ok) { return result; }
			mb_width_ = (width_ + 15) / 16;
			mb_height_ = (height_ + 15) / 16;
			header_.start(a_data + 10, first_size);
			if (const status result = parse_header(a_data + 10 + first_size, a_size - 10 - first_size); result != status::ok) { return result; }

			y_stride_ = size_t {mb_width_} * 16;
			uv_stride_ = size_t {mb_width_} * 8;
			y_.assign(y_stride_ * mb_height_ * 16, 0);
			u_.assign(uv_stride_ * mb_height_ * 8, 0);
			v_.assign(uv_stride_ * mb_height_ * 8, 0);
			blocks_.assign(size_t {mb_width_} * mb_height_, block_info {});
			top_modes_.assign(size_t {mb_width_} * 4, static_cast<uint8_t>(k_b_dc_pred));
			top_contexts_.assign(mb_width_, context {});

			// the macroblocks in raster order, each predicted from the unfiltered pixels before it; the loop filter runs after
			macroblock block;
			for (uint32_t mb_y = 0; mb_y < mb_height_; ++mb_y) {
				if (a_work.exhausted(size_t {mb_width_} * 64)) { return status::budget; }
				bool_decoder& tokens = partitions_[mb_y & (partition_count_ - 1)];
				uint8_t left_modes[4] = {k_b_dc_pred, k_b_dc_pred, k_b_dc_pred, k_b_dc_pred};
				context left;
				for (uint32_t mb_x = 0; mb_x < mb_width_; ++mb_x) {
					parse_modes(block, top_modes_.data() + size_t {mb_x} * 4, left_modes);
					if (header_.overrun()) { return status::webp_truncated; }
					parse_residuals(tokens, block, top_contexts_[mb_x], left);
					if (tokens.overrun()) { return status::webp_truncated; }
					reconstruct(block, mb_x, mb_y);
					blocks_[size_t {mb_y} * mb_width_ + mb_x] = block_info {block.segment, block.subblocks, block.coded};
				}
			}
			if (filter_type_ != 0) {
				for (uint32_t mb_y = 0; mb_y < mb_height_; ++mb_y) {
					if (a_work.exhausted(size_t {mb_width_} * 32)) { return status::budget; }
					for (uint32_t mb_x = 0; mb_x < mb_width_; ++mb_x) { filter_macroblock(mb_x, mb_y); }
				}
			}
			return to_rgba(a_work, a_bitmap);
		}

	private:
		// the macroblock being decoded
		struct macroblock {
			uint8_t segment = 0;
			bool skip = false;
			bool subblocks = false;
			// any coefficient decoded, so the inner edges are filtered
			bool coded = false;
			uint8_t y_mode = k_dc_pred;
			uint8_t uv_mode = k_dc_pred;
			uint8_t modes[16] = {};
			// the 24 blocks' coefficients, dequantized and in raster order: 16 luma, then 4 U and 4 V
			int16_t coefficients[384] = {};
		};
		// what the loop filter needs of each macroblock once it is decoded
		struct block_info {
			uint8_t segment = 0;
			bool subblocks = false;
			bool coded = false;
		};
		// which of the blocks along an edge ended with a coefficient: four luma, two U, two V, and the Y2 block
		struct context {
			uint8_t luma[4] = {};
			uint8_t u[2] = {};
			uint8_t v[2] = {};
			uint8_t y2 = 0;
		};

		status parse_header(const uint8_t* a_partitions, size_t a_partitions_size) {
			bool_decoder& br = header_;
			// colour space and clamping type: one of each is defined, and the decoder clamps always
			br.literal(2);
			const bool segmentation = br.literal(1) != 0;
			if (segmentation) {
				update_map_ = br.literal(1) != 0;
				if (br.literal(1) != 0) {
					absolute_ = br.literal(1) != 0;
					for (int& each : segment_quantizer_) { each = br.literal(1) ? br.signed_literal(7) : 0; }
					for (int& each : segment_filter_) { each = br.literal(1) ? br.signed_literal(6) : 0; }
				}
				if (update_map_) {
					for (uint8_t& each : segment_probability_) { each = br.literal(1) ? static_cast<uint8_t>(br.literal(8)) : 255; }
				}
			}
			const bool simple = br.literal(1) != 0;
			const int level = br.literal(6);
			const int sharpness = br.literal(3);
			int reference_delta = 0;
			int b_pred_delta = 0;
			if (br.literal(1) != 0 && br.literal(1) != 0) {
				// the deltas by reference frame and by mode; a key frame's macroblocks are all intra, and only B_PRED's adjusts
				for (int i = 0; i < 4; ++i) {
					if (br.literal(1)) {
						const int delta = br.signed_literal(6);
						if (i == 0) { reference_delta = delta; }
					}
				}
				for (int i = 0; i < 4; ++i) {
					if (br.literal(1)) {
						const int delta = br.signed_literal(6);
						if (i == 0) { b_pred_delta = delta; }
					}
				}
			}
			partition_count_ = 1u << br.literal(2);

			const int base = br.literal(7);
			int deltas[5] = {};
			for (int& each : deltas) { each = br.literal(1) ? br.signed_literal(4) : 0; }
			// refresh_entropy_probs: there is no later frame
			br.literal(1);

			std::memcpy(coefficient_probability_, k_coefficient_default, sizeof(coefficient_probability_));
			for (int t = 0; t < 4; ++t) {
				for (int b = 0; b < 8; ++b) {
					for (int c = 0; c < 3; ++c) {
						for (int p = 0; p < 11; ++p) {
							if (br.bit(k_coefficient_update[t][b][c][p])) { coefficient_probability_[t][b][c][p] = static_cast<uint8_t>(br.literal(8)); }
						}
					}
				}
			}
			use_skip_ = br.literal(1) != 0;
			skip_probability_ = use_skip_ ? br.literal(8) : 0;
			if (br.overrun()) { return status::webp_truncated; }

			// per segment: the quantizers (section 9.6) and the loop filter's strengths (section 15.4); without segmentation
			// every macroblock is segment 0
			for (int s = 0; s < 4; ++s) {
				int q = base;
				int filter_level = level;
				if (segmentation) {
					q = absolute_ ? segment_quantizer_[s] : base + segment_quantizer_[s];
					filter_level = absolute_ ? segment_filter_[s] : level + segment_filter_[s];
				}
				auto index = [](int a_index, int a_top) { return a_index < 0 ? 0 : a_index > a_top ? a_top : a_index; };
				quantizer& m = quantizers_[s];
				m.y1[0] = k_dc_quant[index(q + deltas[0], 127)];
				m.y1[1] = k_ac_quant[index(q, 127)];
				m.y2[0] = k_dc_quant[index(q + deltas[1], 127)] * 2;
				m.y2[1] = k_ac_quant[index(q + deltas[2], 127)] * 155 / 100;
				if (m.y2[1] < 8) { m.y2[1] = 8; }
				// the chroma DC step stops at 132
				m.uv[0] = k_dc_quant[index(q + deltas[3], 117)];
				m.uv[1] = k_ac_quant[index(q + deltas[4], 127)];
				for (int subblocks = 0; subblocks < 2; ++subblocks) {
					int adjusted = filter_level + reference_delta + (subblocks ? b_pred_delta : 0);
					adjusted = adjusted < 0 ? 0 : adjusted > 63 ? 63 : adjusted;
					filter_strength& f = strengths_[s][subblocks];
					if (adjusted == 0) {
						f = filter_strength {};
						continue;
					}
					int interior = adjusted;
					if (sharpness > 0) {
						interior >>= sharpness > 4 ? 2 : 1;
						if (interior > 9 - sharpness) { interior = 9 - sharpness; }
					}
					if (interior < 1) { interior = 1; }
					f.interior = interior;
					f.limit = 2 * adjusted + interior;
					f.high_edge_variance = adjusted >= 40 ? 2 : adjusted >= 15 ? 1 : 0;
				}
			}
			// a frame whose own level is 0 is not filtered, whatever its segments say
			filter_type_ = level == 0 ? 0 : simple ? 1 : 2;

			// the DCT token partitions (section 9.5): their sizes, three bytes each but the last's, then the partitions
			const size_t table = size_t {3} * (partition_count_ - 1);
			if (a_partitions_size < table) { return status::webp_truncated; }
			const uint8_t* part = a_partitions + table;
			size_t left = a_partitions_size - table;
			for (uint32_t p = 0; p + 1 < partition_count_; ++p) {
				const uint8_t* size_bytes = a_partitions + 3 * size_t {p};
				size_t part_size = size_t {size_bytes[0]} | (size_t {size_bytes[1]} << 8) | (size_t {size_bytes[2]} << 16);
				if (part_size > left) { part_size = left; }
				partitions_[p].start(part, part_size);
				part += part_size;
				left -= part_size;
			}
			if (left == 0) { return status::webp_truncated; }
			partitions_[partition_count_ - 1].start(part, left);
			return status::ok;
		}

		// The macroblock header (section 19.3) from the first partition; a_top and a_left are the subblock modes along the
		// edges, which give the next subblock's probabilities
		void parse_modes(macroblock& a_block, uint8_t* a_top, uint8_t* a_left) {
			bool_decoder& br = header_;
			a_block.segment = update_map_ ? static_cast<uint8_t>(br.tree(k_segment_tree, segment_probability_)) : 0;
			a_block.skip = use_skip_ ? br.bit(skip_probability_) != 0 : false;
			a_block.y_mode = static_cast<uint8_t>(br.tree(k_kf_ymode_tree, k_kf_ymode_probability));
			a_block.subblocks = a_block.y_mode == k_b_pred;
			if (a_block.subblocks) {
				for (int y = 0; y < 4; ++y) {
					int left = a_left[y];
					for (int x = 0; x < 4; ++x) {
						const int mode = br.tree(k_bmode_tree, k_kf_bmode[a_top[x]][left]);
						a_block.modes[y * 4 + x] = static_cast<uint8_t>(mode);
						a_top[x] = static_cast<uint8_t>(mode);
						left = mode;
					}
					a_left[y] = static_cast<uint8_t>(left);
				}
			} else {
				// a whole-block mode stands for the subblock mode that predicts the same way, for the neighbours' contexts
				static constexpr uint8_t k_implied[4] = {k_b_dc_pred, k_b_ve_pred, k_b_he_pred, k_b_tm_pred};
				const uint8_t implied = k_implied[a_block.y_mode];
				for (int i = 0; i < 4; ++i) {
					a_top[i] = implied;
					a_left[i] = implied;
				}
			}
			a_block.uv_mode = static_cast<uint8_t>(br.tree(k_uv_mode_tree, k_kf_uv_mode_probability));
		}

		// One block's tokens (section 13), dequantized into a_out in raster order; the position after the last token that
		// was not end-of-block, which is how far the block reached
		int read_block(bool_decoder& a_br, int a_type, int a_context, const int* a_quant, int a_first, int16_t* a_out) {
			const uint8_t (*bands)[3][11] = coefficient_probability_[a_type];
			int n = a_first;
			const uint8_t* p = bands[k_band[n]][a_context];
			for (; n < 16; ++n) {
				if (!a_br.bit(p[0])) { return n; }
				// a run of zeros, which no end-of-block may interrupt
				while (!a_br.bit(p[1])) {
					if (++n == 16) { return 16; }
					p = bands[k_band[n]][0];
				}
				int value;
				int next_context;
				if (!a_br.bit(p[2])) {
					value = 1;
					next_context = 1;
				} else {
					next_context = 2;
					if (!a_br.bit(p[3])) {
						value = !a_br.bit(p[4]) ? 2 : 3 + a_br.bit(p[5]);
					} else if (!a_br.bit(p[6])) {
						// categories 1 and 2: 5 to 6 and 7 to 10
						value = !a_br.bit(p[7]) ? 5 + a_br.bit(159) : 7 + 2 * a_br.bit(165) + a_br.bit(145);
					} else {
						// categories 3 to 6: 11, 19, 35 and 67 plus their extra bits
						const int high = a_br.bit(p[8]);
						const int category = 2 * high + a_br.bit(p[9 + high]);
						int extra = 0;
						for (const uint8_t* each = k_categories[category]; *each; ++each) { extra = (extra << 1) | a_br.bit(*each); }
						value = extra + 3 + (8 << category);
					}
				}
				const int coefficient = (a_br.bit(128) ? -value : value) * a_quant[n > 0 ? 1 : 0];
				// held in 16 bits as the format's own decoders hold it: only a stream no encoder writes overflows them
				a_out[k_zigzag[n]] = static_cast<int16_t>(coefficient);
				p = bands[k_band[n + 1]][next_context];
			}
			return 16;
		}

		void parse_residuals(bool_decoder& a_br, macroblock& a_block, context& a_top, context& a_left) {
			std::memset(a_block.coefficients, 0, sizeof(a_block.coefficients));
			if (a_block.skip) {
				// no coefficients: the edges' blocks end empty, and a Y2 block's context only where this block has one
				std::memset(a_top.luma, 0, 4);
				std::memset(a_left.luma, 0, 4);
				std::memset(a_top.u, 0, 2);
				std::memset(a_left.u, 0, 2);
				std::memset(a_top.v, 0, 2);
				std::memset(a_left.v, 0, 2);
				if (!a_block.subblocks) { a_top.y2 = a_left.y2 = 0; }
				a_block.coded = false;
				return;
			}
			const quantizer& q = quantizers_[a_block.segment];
			int16_t* out = a_block.coefficients;
			bool coded = false;
			int luma_type = 3;
			int first = 0;
			if (!a_block.subblocks) {
				// the Y2 block holds the luma blocks' DCs, through the inverse Walsh-Hadamard transform (section 14.3)
				int16_t dc[16] = {};
				const int reached = read_block(a_br, 1, a_top.y2 + a_left.y2, q.y2, 0, dc);
				a_top.y2 = a_left.y2 = reached > 0 ? 1 : 0;
				inverse_walsh_hadamard(dc, out);
				luma_type = 0;
				first = 1;
			}
			for (int y = 0; y < 4; ++y) {
				for (int x = 0; x < 4; ++x) {
					int16_t* block = out + (y * 4 + x) * 16;
					const int reached = read_block(a_br, luma_type, a_top.luma[x] + a_left.luma[y], q.y1, first, block);
					a_top.luma[x] = a_left.luma[y] = reached > first ? 1 : 0;
					coded |= reached > 1 || block[0] != 0;
				}
			}
			for (int plane = 0; plane < 2; ++plane) {
				uint8_t* top = plane == 0 ? a_top.u : a_top.v;
				uint8_t* left = plane == 0 ? a_left.u : a_left.v;
				for (int y = 0; y < 2; ++y) {
					for (int x = 0; x < 2; ++x) {
						int16_t* block = out + 256 + plane * 64 + (y * 2 + x) * 16;
						const int reached = read_block(a_br, 2, top[x] + left[y], q.uv, 0, block);
						top[x] = left[y] = reached > 0 ? 1 : 0;
						coded |= reached > 1 || block[0] != 0;
					}
				}
			}
			a_block.coded = coded;
		}

		// RFC 6386 section 14.3: the 16 luma DCs, each into the first coefficient of its block
		static void inverse_walsh_hadamard(const int16_t* a_in, int16_t* a_out) {
			int temporary[16];
			for (int i = 0; i < 4; ++i) {
				const int a1 = a_in[i] + a_in[12 + i];
				const int b1 = a_in[4 + i] + a_in[8 + i];
				const int c1 = a_in[4 + i] - a_in[8 + i];
				const int d1 = a_in[i] - a_in[12 + i];
				temporary[i] = a1 + b1;
				temporary[4 + i] = c1 + d1;
				temporary[8 + i] = a1 - b1;
				temporary[12 + i] = d1 - c1;
			}
			for (int i = 0; i < 4; ++i) {
				const int* row = temporary + 4 * i;
				const int a1 = row[0] + row[3];
				const int b1 = row[1] + row[2];
				const int c1 = row[1] - row[2];
				const int d1 = row[0] - row[3];
				a_out[(4 * i + 0) * 16] = static_cast<int16_t>((a1 + b1 + 3) >> 3);
				a_out[(4 * i + 1) * 16] = static_cast<int16_t>((c1 + d1 + 3) >> 3);
				a_out[(4 * i + 2) * 16] = static_cast<int16_t>((a1 - b1 + 3) >> 3);
				a_out[(4 * i + 3) * 16] = static_cast<int16_t>((d1 - c1 + 3) >> 3);
			}
		}

		// RFC 6386 section 14.4: the inverse DCT of a_in, added to the 4x4 prediction at a_out
		static void add_inverse_dct(const int16_t* a_in, uint8_t* a_out, size_t a_stride) {
			// 20091 / 65536 = sqrt(2) cos(pi / 8) - 1 and 35468 / 65536 = sqrt(2) sin(pi / 8)
			auto mul_cos = [](int a_value) { return ((a_value * 20091) >> 16) + a_value; };
			auto mul_sin = [](int a_value) { return (a_value * 35468) >> 16; };
			int temporary[16];
			for (int i = 0; i < 4; ++i) {
				const int a1 = a_in[i] + a_in[8 + i];
				const int b1 = a_in[i] - a_in[8 + i];
				const int c1 = mul_sin(a_in[4 + i]) - mul_cos(a_in[12 + i]);
				const int d1 = mul_cos(a_in[4 + i]) + mul_sin(a_in[12 + i]);
				temporary[i] = a1 + d1;
				temporary[4 + i] = b1 + c1;
				temporary[8 + i] = b1 - c1;
				temporary[12 + i] = a1 - d1;
			}
			for (int i = 0; i < 4; ++i) {
				const int* row = temporary + 4 * i;
				const int a1 = row[0] + row[2];
				const int b1 = row[0] - row[2];
				const int c1 = mul_sin(row[1]) - mul_cos(row[3]);
				const int d1 = mul_cos(row[1]) + mul_sin(row[3]);
				uint8_t* out = a_out + i * a_stride;
				out[0] = static_cast<uint8_t>(clamp_255(out[0] + ((a1 + d1 + 4) >> 3)));
				out[1] = static_cast<uint8_t>(clamp_255(out[1] + ((b1 + c1 + 4) >> 3)));
				out[2] = static_cast<uint8_t>(clamp_255(out[2] + ((b1 - c1 + 4) >> 3)));
				out[3] = static_cast<uint8_t>(clamp_255(out[3] + ((a1 - d1 + 4) >> 3)));
			}
		}

		static bool any_coefficient(const int16_t* a_block) {
			for (int i = 0; i < 16; ++i) {
				if (a_block[i] != 0) { return true; }
			}
			return false;
		}

		// A whole-block prediction (section 12.2) of a_size square at a_out: above the frame is 127, left of it 129, the
		// corner the one of those it lies in; DC averages only the edges inside the frame, and 128 where there are none
		static void predict_block(uint8_t* a_out, size_t a_stride, int a_size, int a_mode, bool a_has_above, bool a_has_left) {
			uint8_t above[16];
			uint8_t left[16];
			for (int i = 0; i < a_size; ++i) {
				above[i] = a_has_above ? a_out[i - static_cast<ptrdiff_t>(a_stride)] : 127;
				left[i] = a_has_left ? (a_out + i * a_stride)[-1] : 129;
			}
			const int corner = !a_has_above ? 127 : !a_has_left ? 129 : a_out[-static_cast<ptrdiff_t>(a_stride) - 1];
			const int shift = a_size == 16 ? 4 : 3;
			for (int y = 0; y < a_size; ++y) {
				uint8_t* row = a_out + y * a_stride;
				for (int x = 0; x < a_size; ++x) {
					switch (a_mode) {
						case k_v_pred: row[x] = above[x]; break;
						case k_h_pred: row[x] = left[y]; break;
						case k_tm_pred: row[x] = static_cast<uint8_t>(clamp_255(left[y] + above[x] - corner)); break;
						default: break;
					}
				}
			}
			if (a_mode != k_dc_pred) { return; }
			int sum = 0;
			int value = 128;
			if (a_has_above && a_has_left) {
				for (int i = 0; i < a_size; ++i) { sum += above[i] + left[i]; }
				value = (sum + (1 << shift)) >> (shift + 1);
			} else if (a_has_above || a_has_left) {
				for (int i = 0; i < a_size; ++i) { sum += a_has_above ? above[i] : left[i]; }
				value = (sum + (1 << (shift - 1))) >> shift;
			}
			for (int y = 0; y < a_size; ++y) { std::memset(a_out + y * a_stride, value, a_size); }
		}

		// RFC 6386 section 12.3's subblock prediction into the 4x4 B at a_out; a_above is A[-1] to A[7] (A[-1] the corner),
		// a_left is L[0] to L[3]
		static void predict_subblock(uint8_t* a_out, size_t a_stride, int a_mode, const uint8_t* a_above, const uint8_t* a_left) {
			const uint8_t* A = a_above + 1;
			const uint8_t* L = a_left;
			// the 9 edge pixels from the bottom of the left column round to the end of the above row
			const uint8_t E[9] = {L[3], L[2], L[1], L[0], A[-1], A[0], A[1], A[2], A[3]};
			auto avg3 = [](int a_x, int a_y, int a_z) { return static_cast<uint8_t>((a_x + a_y + a_y + a_z + 2) >> 2); };
			auto avg3p = [&](const uint8_t* a_p) { return avg3(a_p[-1], a_p[0], a_p[1]); };
			auto avg2p = [](const uint8_t* a_p) { return static_cast<uint8_t>((a_p[0] + a_p[1] + 1) >> 1); };
			uint8_t B[4][4];
			switch (a_mode) {
				case k_b_dc_pred: {
					int v = 4;
					for (int i = 0; i < 4; ++i) { v += A[i] + L[i]; }
					std::memset(B, v >> 3, sizeof(B));
					break;
				}
				case k_b_tm_pred:
					for (int r = 0; r < 4; ++r) {
						for (int c = 0; c < 4; ++c) { B[r][c] = static_cast<uint8_t>(clamp_255(L[r] + A[c] - A[-1])); }
					}
					break;
				case k_b_ve_pred:
					for (int c = 0; c < 4; ++c) { B[0][c] = B[1][c] = B[2][c] = B[3][c] = avg3p(A + c); }
					break;
				case k_b_he_pred: {
					// the left column's own corner is A[-1]; below the bottom there is only L[3] again
					const uint8_t column[6] = {A[-1], L[0], L[1], L[2], L[3], L[3]};
					for (int r = 0; r < 4; ++r) { std::memset(B[r], avg3p(column + 1 + r), 4); }
					break;
				}
				case k_b_ld_pred:
					B[0][0] = avg3p(A + 1);
					B[0][1] = B[1][0] = avg3p(A + 2);
					B[0][2] = B[1][1] = B[2][0] = avg3p(A + 3);
					B[0][3] = B[1][2] = B[2][1] = B[3][0] = avg3p(A + 4);
					B[1][3] = B[2][2] = B[3][1] = avg3p(A + 5);
					B[2][3] = B[3][2] = avg3p(A + 6);
					B[3][3] = avg3(A[6], A[7], A[7]);
					break;
				case k_b_rd_pred:
					B[3][0] = avg3p(E + 1);
					B[3][1] = B[2][0] = avg3p(E + 2);
					B[3][2] = B[2][1] = B[1][0] = avg3p(E + 3);
					B[3][3] = B[2][2] = B[1][1] = B[0][0] = avg3p(E + 4);
					B[2][3] = B[1][2] = B[0][1] = avg3p(E + 5);
					B[1][3] = B[0][2] = avg3p(E + 6);
					B[0][3] = avg3p(E + 7);
					break;
				case k_b_vr_pred:
					B[3][0] = avg3p(E + 2);
					B[2][0] = avg3p(E + 3);
					B[3][1] = B[1][0] = avg3p(E + 4);
					B[2][1] = B[0][0] = avg2p(E + 4);
					B[3][2] = B[1][1] = avg3p(E + 5);
					B[2][2] = B[0][1] = avg2p(E + 5);
					B[3][3] = B[1][2] = avg3p(E + 6);
					B[2][3] = B[0][2] = avg2p(E + 6);
					B[1][3] = avg3p(E + 7);
					B[0][3] = avg2p(E + 7);
					break;
				case k_b_vl_pred:
					B[0][0] = avg2p(A);
					B[1][0] = avg3p(A + 1);
					B[2][0] = B[0][1] = avg2p(A + 1);
					B[1][1] = B[3][0] = avg3p(A + 2);
					B[2][1] = B[0][2] = avg2p(A + 2);
					B[3][1] = B[1][2] = avg3p(A + 3);
					B[2][2] = B[0][3] = avg2p(A + 3);
					B[3][2] = B[1][3] = avg3p(A + 4);
					B[2][3] = avg3p(A + 5);
					B[3][3] = avg3p(A + 6);
					break;
				case k_b_hd_pred:
					B[3][0] = avg2p(E);
					B[3][1] = avg3p(E + 1);
					B[2][0] = B[3][2] = avg2p(E + 1);
					B[2][1] = B[3][3] = avg3p(E + 2);
					B[2][2] = B[1][0] = avg2p(E + 2);
					B[2][3] = B[1][1] = avg3p(E + 3);
					B[1][2] = B[0][0] = avg2p(E + 3);
					B[1][3] = B[0][1] = avg3p(E + 4);
					B[0][2] = avg3p(E + 5);
					B[0][3] = avg3p(E + 6);
					break;
				default:
					B[0][0] = avg2p(L);
					B[0][1] = avg3p(L + 1);
					B[0][2] = B[1][0] = avg2p(L + 1);
					B[0][3] = B[1][1] = avg3p(L + 2);
					B[1][2] = B[2][0] = avg2p(L + 2);
					B[1][3] = B[2][1] = avg3(L[2], L[3], L[3]);
					B[2][2] = B[2][3] = B[3][0] = B[3][1] = B[3][2] = B[3][3] = L[3];
					break;
			}
			for (int r = 0; r < 4; ++r) { std::memcpy(a_out + r * a_stride, B[r], 4); }
		}

		void reconstruct(const macroblock& a_block, uint32_t a_mb_x, uint32_t a_mb_y) {
			uint8_t* y_out = y_.data() + size_t {a_mb_y} * 16 * y_stride_ + size_t {a_mb_x} * 16;
			const bool has_above = a_mb_y > 0;
			const bool has_left = a_mb_x > 0;
			if (a_block.subblocks) {
				// the four pixels above and right of the macroblock serve its right column of subblocks: the next macroblock's
				// bottom row above, the last pixel above repeated at the frame's right edge, 127 on the top row
				uint8_t above_right[4];
				for (int i = 0; i < 4; ++i) {
					if (!has_above) {
						above_right[i] = 127;
					} else if (a_mb_x + 1 == mb_width_) {
						above_right[i] = y_out[-static_cast<ptrdiff_t>(y_stride_) + 15];
					} else {
						above_right[i] = y_out[-static_cast<ptrdiff_t>(y_stride_) + 16 + i];
					}
				}
				for (int sy = 0; sy < 4; ++sy) {
					for (int sx = 0; sx < 4; ++sx) {
						uint8_t* out = y_out + size_t(sy * 4) * y_stride_ + sx * 4;
						const bool top_edge = !has_above && sy == 0;
						const bool left_edge = !has_left && sx == 0;
						uint8_t above[9];
						uint8_t left[4];
						above[0] = top_edge ? 127 : left_edge ? 129 : out[-static_cast<ptrdiff_t>(y_stride_) - 1];
						for (int i = 0; i < 4; ++i) {
							above[1 + i] = top_edge ? 127 : out[-static_cast<ptrdiff_t>(y_stride_) + i];
							above[5 + i] = sx == 3 ? above_right[i] : top_edge ? 127 : out[-static_cast<ptrdiff_t>(y_stride_) + 4 + i];
							left[i] = left_edge ? 129 : (out + i * y_stride_)[-1];
						}
						predict_subblock(out, y_stride_, a_block.modes[sy * 4 + sx], above, left);
						const int16_t* coefficients = a_block.coefficients + (sy * 4 + sx) * 16;
						if (any_coefficient(coefficients)) { add_inverse_dct(coefficients, out, y_stride_); }
					}
				}
			} else {
				predict_block(y_out, y_stride_, 16, a_block.y_mode, has_above, has_left);
				for (int b = 0; b < 16; ++b) {
					const int16_t* coefficients = a_block.coefficients + b * 16;
					if (any_coefficient(coefficients)) { add_inverse_dct(coefficients, y_out + size_t((b / 4) * 4) * y_stride_ + (b % 4) * 4, y_stride_); }
				}
			}
			for (int plane = 0; plane < 2; ++plane) {
				uint8_t* out = (plane == 0 ? u_ : v_).data() + size_t {a_mb_y} * 8 * uv_stride_ + size_t {a_mb_x} * 8;
				predict_block(out, uv_stride_, 8, a_block.uv_mode, has_above, has_left);
				for (int b = 0; b < 4; ++b) {
					const int16_t* coefficients = a_block.coefficients + 256 + plane * 64 + b * 16;
					if (any_coefficient(coefficients)) { add_inverse_dct(coefficients, out + size_t((b / 2) * 4) * uv_stride_ + (b % 2) * 4, uv_stride_); }
				}
			}
		}

		// The loop filters of section 15, on the edge between p[-step] and p[0]
		static int signed_clamp(int a_value, int a_low, int a_high) { return a_value < a_low ? a_low : a_value > a_high ? a_high : a_value; }
		static int magnitude(int a_value) { return a_value < 0 ? -a_value : a_value; }

		// the common adjustment with the outer taps: two pixels change
		static void filter_two(uint8_t* a_p, ptrdiff_t a_step) {
			const int p1 = a_p[-2 * a_step], p0 = a_p[-a_step], q0 = a_p[0], q1 = a_p[a_step];
			const int a = 3 * (q0 - p0) + signed_clamp(p1 - q1, -128, 127);
			const int a1 = signed_clamp((a + 4) >> 3, -16, 15);
			const int a2 = signed_clamp((a + 3) >> 3, -16, 15);
			a_p[-a_step] = static_cast<uint8_t>(clamp_255(p0 + a2));
			a_p[0] = static_cast<uint8_t>(clamp_255(q0 - a1));
		}
		// a subblock edge without high variance: four pixels change
		static void filter_four(uint8_t* a_p, ptrdiff_t a_step) {
			const int p1 = a_p[-2 * a_step], p0 = a_p[-a_step], q0 = a_p[0], q1 = a_p[a_step];
			const int a = 3 * (q0 - p0);
			const int a1 = signed_clamp((a + 4) >> 3, -16, 15);
			const int a2 = signed_clamp((a + 3) >> 3, -16, 15);
			const int a3 = (a1 + 1) >> 1;
			a_p[-2 * a_step] = static_cast<uint8_t>(clamp_255(p1 + a3));
			a_p[-a_step] = static_cast<uint8_t>(clamp_255(p0 + a2));
			a_p[0] = static_cast<uint8_t>(clamp_255(q0 - a1));
			a_p[a_step] = static_cast<uint8_t>(clamp_255(q1 - a3));
		}
		// a macroblock edge without high variance: six pixels change
		static void filter_six(uint8_t* a_p, ptrdiff_t a_step) {
			const int p2 = a_p[-3 * a_step], p1 = a_p[-2 * a_step], p0 = a_p[-a_step];
			const int q0 = a_p[0], q1 = a_p[a_step], q2 = a_p[2 * a_step];
			const int w = signed_clamp(3 * (q0 - p0) + signed_clamp(p1 - q1, -128, 127), -128, 127);
			const int a1 = (27 * w + 63) >> 7;
			const int a2 = (18 * w + 63) >> 7;
			const int a3 = (9 * w + 63) >> 7;
			a_p[-3 * a_step] = static_cast<uint8_t>(clamp_255(p2 + a3));
			a_p[-2 * a_step] = static_cast<uint8_t>(clamp_255(p1 + a2));
			a_p[-a_step] = static_cast<uint8_t>(clamp_255(p0 + a1));
			a_p[0] = static_cast<uint8_t>(clamp_255(q0 - a1));
			a_p[a_step] = static_cast<uint8_t>(clamp_255(q1 - a2));
			a_p[2 * a_step] = static_cast<uint8_t>(clamp_255(q2 - a3));
		}
		// the edge limit: 2 |p0 - q0| + |p1 - q1| / 2 at most a_limit
		static bool within_edge(const uint8_t* a_p, ptrdiff_t a_step, int a_limit) {
			return 4 * magnitude(a_p[-a_step] - a_p[0]) + magnitude(a_p[-2 * a_step] - a_p[a_step]) <= 2 * a_limit + 1;
		}
		static bool within_interior(const uint8_t* a_p, ptrdiff_t a_step, int a_interior) {
			const int p3 = a_p[-4 * a_step], p2 = a_p[-3 * a_step], p1 = a_p[-2 * a_step], p0 = a_p[-a_step];
			const int q0 = a_p[0], q1 = a_p[a_step], q2 = a_p[2 * a_step], q3 = a_p[3 * a_step];
			return magnitude(p3 - p2) <= a_interior && magnitude(p2 - p1) <= a_interior && magnitude(p1 - p0) <= a_interior &&
			       magnitude(q3 - q2) <= a_interior && magnitude(q2 - q1) <= a_interior && magnitude(q1 - q0) <= a_interior;
		}
		static bool high_variance(const uint8_t* a_p, ptrdiff_t a_step, int a_threshold) {
			return magnitude(a_p[-2 * a_step] - a_p[-a_step]) > a_threshold || magnitude(a_p[a_step] - a_p[0]) > a_threshold;
		}

		// a_count pixels along an edge, a_across apart across it and a_along apart along it
		static void filter_simple_edge(uint8_t* a_p, ptrdiff_t a_across, ptrdiff_t a_along, int a_count, int a_limit) {
			for (int i = 0; i < a_count; ++i, a_p += a_along) {
				if (within_edge(a_p, a_across, a_limit)) { filter_two(a_p, a_across); }
			}
		}
		static void filter_normal_edge(uint8_t* a_p, ptrdiff_t a_across, ptrdiff_t a_along, int a_count, const filter_strength& a_strength, bool a_macroblock_edge) {
			const int limit = a_macroblock_edge ? a_strength.limit + 4 : a_strength.limit;
			for (int i = 0; i < a_count; ++i, a_p += a_along) {
				if (!within_edge(a_p, a_across, limit) || !within_interior(a_p, a_across, a_strength.interior)) { continue; }
				if (high_variance(a_p, a_across, a_strength.high_edge_variance)) {
					filter_two(a_p, a_across);
				} else if (a_macroblock_edge) {
					filter_six(a_p, a_across);
				} else {
					filter_four(a_p, a_across);
				}
			}
		}

		// One macroblock's edges, in the order of section 15.1: its left edge, its inner vertical edges, its top edge, its
		// inner horizontal edges; the inner edges only where the block has coefficients or subblock modes
		void filter_macroblock(uint32_t a_mb_x, uint32_t a_mb_y) {
			const block_info& block = blocks_[size_t {a_mb_y} * mb_width_ + a_mb_x];
			const filter_strength& strength = strengths_[block.segment][block.subblocks ? 1 : 0];
			if (strength.limit == 0) { return; }
			const bool inner = block.subblocks || block.coded;
			const ptrdiff_t ys = static_cast<ptrdiff_t>(y_stride_);
			const ptrdiff_t uvs = static_cast<ptrdiff_t>(uv_stride_);
			uint8_t* y = y_.data() + size_t {a_mb_y} * 16 * y_stride_ + size_t {a_mb_x} * 16;
			if (filter_type_ == 1) {
				if (a_mb_x > 0) { filter_simple_edge(y, 1, ys, 16, strength.limit + 4); }
				if (inner) {
					for (int i = 4; i < 16; i += 4) { filter_simple_edge(y + i, 1, ys, 16, strength.limit); }
				}
				if (a_mb_y > 0) { filter_simple_edge(y, ys, 1, 16, strength.limit + 4); }
				if (inner) {
					for (int i = 4; i < 16; i += 4) { filter_simple_edge(y + i * ys, ys, 1, 16, strength.limit); }
				}
				return;
			}
			uint8_t* u = u_.data() + size_t {a_mb_y} * 8 * uv_stride_ + size_t {a_mb_x} * 8;
			uint8_t* v = v_.data() + size_t {a_mb_y} * 8 * uv_stride_ + size_t {a_mb_x} * 8;
			if (a_mb_x > 0) {
				filter_normal_edge(y, 1, ys, 16, strength, true);
				filter_normal_edge(u, 1, uvs, 8, strength, true);
				filter_normal_edge(v, 1, uvs, 8, strength, true);
			}
			if (inner) {
				for (int i = 4; i < 16; i += 4) { filter_normal_edge(y + i, 1, ys, 16, strength, false); }
				filter_normal_edge(u + 4, 1, uvs, 8, strength, false);
				filter_normal_edge(v + 4, 1, uvs, 8, strength, false);
			}
			if (a_mb_y > 0) {
				filter_normal_edge(y, ys, 1, 16, strength, true);
				filter_normal_edge(u, uvs, 1, 8, strength, true);
				filter_normal_edge(v, uvs, 1, 8, strength, true);
			}
			if (inner) {
				for (int i = 4; i < 16; i += 4) { filter_normal_edge(y + i * ys, ys, 1, 16, strength, false); }
				filter_normal_edge(u + 4 * uvs, uvs, 1, 8, strength, false);
				filter_normal_edge(v + 4 * uvs, uvs, 1, 8, strength, false);
			}
		}

		// Rec. 601 studio-range Y'CbCr to RGB in 14-bit fixed point (1.164, 1.596, 0.391, 0.813, 2.018), rounded
		static uint8_t to_8(int a_value) { return static_cast<uint8_t>(a_value < 0 ? 0 : a_value > (255 << 6) ? 255 : a_value >> 6); }
		static void put_rgb(uint8_t* a_out, int a_y, int a_u, int a_v) {
			const int luma = (a_y * 19077) >> 8;
			a_out[0] = to_8(luma + ((a_v * 26149) >> 8) - 14234);
			a_out[1] = to_8(luma - ((a_u * 6419) >> 8) - ((a_v * 13320) >> 8) + 8708);
			a_out[2] = to_8(luma + ((a_u * 33050) >> 8) - 17685);
			a_out[3] = 255;
		}

		// One or two output rows from two chroma rows: each pixel's chroma is the bilinear blend (9, 3, 3, 1 sixteenths) of
		// the four chroma samples around it, chroma samples sitting between the luma pairs; a_bottom_y null for a single row
		void upsample_rows(const uint8_t* a_top_y, const uint8_t* a_bottom_y, const uint8_t* a_top_u, const uint8_t* a_top_v,
		                   const uint8_t* a_u, const uint8_t* a_v, uint8_t* a_top_out, uint8_t* a_bottom_out) const {
			const int length = static_cast<int>(width_);
			const int pairs = (length - 1) >> 1;
			int tl_u = a_top_u[0], tl_v = a_top_v[0];
			int l_u = a_u[0], l_v = a_v[0];
			put_rgb(a_top_out, a_top_y[0], (3 * tl_u + l_u + 2) >> 2, (3 * tl_v + l_v + 2) >> 2);
			if (a_bottom_y) { put_rgb(a_bottom_out, a_bottom_y[0], (3 * l_u + tl_u + 2) >> 2, (3 * l_v + tl_v + 2) >> 2); }
			for (int x = 1; x <= pairs; ++x) {
				const int t_u = a_top_u[x], t_v = a_top_v[x];
				const int c_u = a_u[x], c_v = a_v[x];
				const int average_u = tl_u + t_u + l_u + c_u + 8;
				const int average_v = tl_v + t_v + l_v + c_v + 8;
				const int diagonal_12_u = (average_u + 2 * (t_u + l_u)) >> 3;
				const int diagonal_12_v = (average_v + 2 * (t_v + l_v)) >> 3;
				const int diagonal_03_u = (average_u + 2 * (tl_u + c_u)) >> 3;
				const int diagonal_03_v = (average_v + 2 * (tl_v + c_v)) >> 3;
				put_rgb(a_top_out + (2 * x - 1) * 4, a_top_y[2 * x - 1], (diagonal_12_u + tl_u) >> 1, (diagonal_12_v + tl_v) >> 1);
				put_rgb(a_top_out + (2 * x) * 4, a_top_y[2 * x], (diagonal_03_u + t_u) >> 1, (diagonal_03_v + t_v) >> 1);
				if (a_bottom_y) {
					put_rgb(a_bottom_out + (2 * x - 1) * 4, a_bottom_y[2 * x - 1], (diagonal_03_u + l_u) >> 1, (diagonal_03_v + l_v) >> 1);
					put_rgb(a_bottom_out + (2 * x) * 4, a_bottom_y[2 * x], (diagonal_12_u + c_u) >> 1, (diagonal_12_v + c_v) >> 1);
				}
				tl_u = t_u;
				tl_v = t_v;
				l_u = c_u;
				l_v = c_v;
			}
			if ((length & 1) == 0) {
				put_rgb(a_top_out + (length - 1) * 4, a_top_y[length - 1], (3 * tl_u + l_u + 2) >> 2, (3 * tl_v + l_v + 2) >> 2);
				if (a_bottom_y) { put_rgb(a_bottom_out + (length - 1) * 4, a_bottom_y[length - 1], (3 * l_u + tl_u + 2) >> 2, (3 * l_v + tl_v + 2) >> 2); }
			}
		}

		status to_rgba(const work_hook& a_work, bitmap& a_bitmap) {
			a_bitmap.width = width_;
			a_bitmap.height = height_;
			a_bitmap.rgba.assign(size_t {width_} * height_ * 4, 0);
			const size_t out_stride = size_t {width_} * 4;
			auto y_row = [&](uint32_t a_row) { return y_.data() + a_row * y_stride_; };
			auto u_row = [&](uint32_t a_row) { return u_.data() + a_row * uv_stride_; };
			auto v_row = [&](uint32_t a_row) { return v_.data() + a_row * uv_stride_; };
			auto out_row = [&](uint32_t a_row) { return a_bitmap.rgba.data() + a_row * out_stride; };
			// the first row from the first chroma row alone, then each pair of rows between two chroma rows, then an even
			// height's last row from the last chroma row alone
			upsample_rows(y_row(0), nullptr, u_row(0), v_row(0), u_row(0), v_row(0), out_row(0), nullptr);
			const uint32_t chroma_rows = (height_ + 1) / 2;
			for (uint32_t c = 1; c < chroma_rows; ++c) {
				if (a_work.exhausted(width_ / 2 + 1)) { return status::budget; }
				upsample_rows(y_row(2 * c - 1), y_row(2 * c), u_row(c - 1), v_row(c - 1), u_row(c), v_row(c), out_row(2 * c - 1), out_row(2 * c));
			}
			if ((height_ & 1) == 0) {
				const uint32_t last = chroma_rows - 1;
				upsample_rows(y_row(height_ - 1), nullptr, u_row(last), v_row(last), u_row(last), v_row(last), out_row(height_ - 1), nullptr);
			}
			return status::ok;
		}

		uint32_t width_ = 0;
		uint32_t height_ = 0;
		uint32_t mb_width_ = 0;
		uint32_t mb_height_ = 0;

		bool_decoder header_;
		bool_decoder partitions_[8];
		uint32_t partition_count_ = 1;

		bool update_map_ = false;
		// without segment data the values are absolute zeros, as the format's own decoder holds them
		bool absolute_ = true;
		int segment_quantizer_[4] = {};
		int segment_filter_[4] = {};
		uint8_t segment_probability_[3] = {255, 255, 255};
		bool use_skip_ = false;
		int skip_probability_ = 0;
		uint8_t coefficient_probability_[4][8][3][11] = {};
		quantizer quantizers_[4];
		filter_strength strengths_[4][2];
		// 0: none, 1: simple, 2: normal
		int filter_type_ = 0;

		std::vector<block_info> blocks_;
		std::vector<uint8_t> top_modes_;
		std::vector<context> top_contexts_;
		size_t y_stride_ = 0;
		size_t uv_stride_ = 0;
		std::vector<uint8_t> y_;
		std::vector<uint8_t> u_;
		std::vector<uint8_t> v_;
	};

} // namespace vp8_detail

	status read_vp8_size(const uint8_t* a_data, size_t a_size, uint32_t& a_width, uint32_t& a_height) {
		size_t first_size = 0;
		return vp8_detail::read_frame_tag(a_data, a_size, a_width, a_height, first_size);
	}

	status decode_vp8(const uint8_t* a_data, size_t a_size, const work_hook& a_work, bitmap& a_bitmap) {
		try {
			auto state = std::make_unique<vp8_detail::decoder>();
			return state->decode(a_data, a_size, a_work, a_bitmap);
		} catch (const std::bad_alloc&) {
			return status::out_of_memory;
		} catch (const std::length_error&) {
			return status::out_of_memory;
		}
	}

} // namespace image_codec
} // namespace jai

#endif
