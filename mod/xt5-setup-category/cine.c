/* CINE halation engine (cine.h): integer only, no libc, aligned 32-bit pixel access.
 * Mirrors the float model tools/cine/cine_ref.py step for step; tools/cine/test_cine.py holds it to it.
 *
 * Fixed point:
 *   S(Y) Q15 (<= 1.15); per-column-of-cells sums of S and S * offset (offsets in 1/(2 cell) cells).
 *   Splat map Q13 in the caller's uint16 cells (mass-preserving bilinear deposits, saturating).
 *   Blur: vertical taps into a Q29 row (u32), horizontal in u64, times 2 pi sigma^2 -> blur Q24.
 *   h = E * blur^0.75 through log2/exp2 (Q16 logs) -> Q11 back into the map (<= 32).
 *   Per pixel: h, A bilinear in Q19; edge P from r2 = (log2 A - log2 h) / (log2 A - log2 tau) via a
 *   Q15 table; light and colour in Q24 linear; encode: a bucket table, then a short walk over the code
 *   midpoints.
 * Speed (camera, 2026-12-08, output byte-identical to the camera-approved 3b2540b): the frame is uncached,
 * so its loads are issued in batches (gather, sample_row); per lit pixel the binary-search encode,
 * repeated log2(A) and below-knee shoulder calls are gone; the blur skips empty cells. */
#include <stddef.h>
#include <stdint.h>
#include "cine.h"

typedef uint32_t u32;
typedef int32_t s32;
typedef uint16_t u16;
typedef uint64_t u64;
typedef int64_t s64;
typedef uintptr_t address;

/* Frame reads (X-T5 build): the still plane is uncached, so FM_CINE_VIEW (halo.c) gives a cached read-only
 * view of [p, p + bytes) with its lines dropped first, or p itself when there is none. Writes always go to
 * the frame. Without it (host, X-E5) reads go to the frame. */
#ifdef FM_CINE_VIEW
const volatile void *FM_CINE_VIEW(const volatile void *p, uint32_t bytes);
#define VIEW(p, bytes) ((const u32 *)(address)FM_CINE_VIEW((p), (bytes)))
#else
#define VIEW(p, bytes) ((const u32 *)(p))
#endif

/* Blur taps each side; peak disc radius (cells); largest cell; row buffers for 8192 px at 24-px cells; most
 * cell rows (8192 px at the smallest cell). */
enum { TAPS = 6, RING = TAPS + 1, DISC = 4, MAX_CELL = 64, MAX_COLUMNS = 342, MAX_ROWS = 8192 / 4 };

/* ---- BEGIN GENERATED TABLES (tools/cine/gen_tables.py; do not edit by hand) ---- */
/* lin(k / 2) = ((k / 2) / 255)^2.2, Q24, k = 0..510. */
static const u32 lin_half[511] = {
    0, 19, 85, 208, 391, 639, 955, 1341,
    1798, 2330, 2938, 3624, 4388, 5233, 6160, 7169,
    8263, 9442, 10707, 12059, 13500, 15030, 16649, 18360,
    20162, 22056, 24044, 26126, 28302, 30573, 32941, 35405,
    37966, 40625, 43383, 46240, 49196, 52253, 55410, 58669,
    62029, 65492, 69058, 72727, 76500, 80377, 84359, 88447,
    92640, 96939, 101344, 105857, 110477, 115205, 120042, 124987,
    130041, 135204, 140478, 145861, 151356, 156961, 162677, 168506,
    174446, 180499, 186665, 192943, 199336, 205842, 212462, 219197,
    226046, 233011, 240091, 247286, 254598, 262026, 269571, 277233,
    285012, 292909, 300923, 309056, 317307, 325677, 334166, 342774,
    351502, 360349, 369317, 378405, 387613, 396943, 406394, 415966,
    425659, 435475, 445413, 455473, 465656, 475962, 486391, 496944,
    507620, 518420, 529345, 540393, 551566, 562864, 574288, 585836,
    597510, 609310, 621235, 633287, 645466, 657771, 670202, 682761,
    695447, 708261, 721202, 734272, 747469, 760795, 774249, 787832,
    801544, 815385, 829356, 843456, 857686, 872045, 886535, 901156,
    915906, 930788, 945800, 960944, 976219, 991625, 1007163, 1022833,
    1038635, 1054569, 1070636, 1086835, 1103167, 1119632, 1136230, 1152961,
    1169826, 1186825, 1203957, 1221224, 1238624, 1256159, 1273829, 1291633,
    1309572, 1327646, 1345856, 1364201, 1382681, 1401297, 1420049, 1438937,
    1457961, 1477122, 1496419, 1515853, 1535423, 1555131, 1574976, 1594958,
    1615078, 1635335, 1655730, 1676263, 1696934, 1717744, 1738692, 1759778,
    1781003, 1802367, 1823870, 1845513, 1867294, 1889215, 1911276, 1933477,
    1955817, 1978297, 2000918, 2023679, 2046581, 2069623, 2092806, 2116130,
    2139595, 2163201, 2186948, 2210837, 2234868, 2259040, 2283355, 2307811,
    2332410, 2357151, 2382034, 2407060, 2432229, 2457540, 2482995, 2508593,
    2534333, 2560218, 2586246, 2612417, 2638733, 2665192, 2691795, 2718543,
    2745435, 2772471, 2799652, 2826978, 2854448, 2882064, 2909824, 2937730,
    2965781, 2993978, 3022320, 3050808, 3079441, 3108221, 3137147, 3166219,
    3195437, 3224802, 3254313, 3283971, 3313776, 3343728, 3373826, 3404073,
    3434466, 3465007, 3495695, 3526531, 3557515, 3588646, 3619926, 3651354,
    3682930, 3714654, 3746527, 3778548, 3810719, 3843038, 3875505, 3908122,
    3940889, 3973804, 4006869, 4040083, 4073447, 4106960, 4140624, 4174437,
    4208401, 4242514, 4276778, 4311193, 4345758, 4380473, 4415339, 4450356,
    4485524, 4520843, 4556313, 4591934, 4627707, 4663631, 4699707, 4735934,
    4772314, 4808845, 4845528, 4882363, 4919351, 4956490, 4993783, 5031227,
    5068825, 5106575, 5144478, 5182534, 5220742, 5259104, 5297620, 5336288,
    5375110, 5414086, 5453215, 5492498, 5531935, 5571526, 5611271, 5651170,
    5691223, 5731431, 5771793, 5812309, 5852981, 5893807, 5934787, 5975923,
    6017214, 6058660, 6100261, 6142018, 6183930, 6225997, 6268220, 6310599,
    6353133, 6395824, 6438670, 6481673, 6524831, 6568146, 6611618, 6655246,
    6699030, 6742971, 6787069, 6831323, 6875735, 6920304, 6965029, 7009912,
    7054952, 7100150, 7145505, 7191018, 7236688, 7282516, 7328502, 7374646,
    7420948, 7467408, 7514026, 7560802, 7607737, 7654831, 7702083, 7749493,
    7797062, 7844791, 7892678, 7940724, 7988929, 8037293, 8085817, 8134500,
    8183342, 8232344, 8281506, 8330827, 8380308, 8429949, 8479750, 8529711,
    8579832, 8630113, 8680555, 8731156, 8781919, 8832842, 8883925, 8935170,
    8986575, 9038141, 9089868, 9141756, 9193805, 9246016, 9298388, 9350921,
    9403615, 9456472, 9509489, 9562669, 9616010, 9669513, 9723179, 9777006,
    9830995, 9885147, 9939461, 9993937, 10048576, 10103377, 10158341, 10213467,
    10268757, 10324209, 10379824, 10435602, 10491543, 10547648, 10603916, 10660347,
    10716941, 10773699, 10830620, 10887705, 10944954, 11002367, 11059943, 11117684,
    11175588, 11233657, 11291890, 11350287, 11408848, 11467574, 11526464, 11585519,
    11644739, 11704123, 11763672, 11823386, 11883265, 11943309, 12003518, 12063892,
    12124432, 12185137, 12246007, 12307043, 12368244, 12429611, 12491144, 12552842,
    12614706, 12676736, 12738933, 12801295, 12863823, 12926518, 12989379, 13052406,
    13115600, 13178960, 13242487, 13306181, 13370041, 13434068, 13498262, 13562623,
    13627151, 13691846, 13756708, 13821738, 13886934, 13952299, 14017830, 14083529,
    14149396, 14215431, 14281633, 14348003, 14414541, 14481246, 14548120, 14615162,
    14682372, 14749751, 14817297, 14885012, 14952896, 15020948, 15089168, 15157557,
    15226115, 15294842, 15363738, 15432802, 15502036, 15571438, 15641010, 15710751,
    15780661, 15850741, 15920990, 15991408, 16061996, 16132754, 16203681, 16274778,
    16346045, 16417482, 16489088, 16560865, 16632812, 16704929, 16777216,
};
/* S(Y), Q15, Y = 226..255 (S = 0 at and below 225). */
static const u16 source_q15[30] = {
    27, 110, 248, 444, 697, 1009, 1381, 1813, 2307, 2863,
    3483, 4166, 4915, 5020, 5336, 5867, 6616, 7587, 8782, 10204,
    11857, 13745, 15870, 18237, 20847, 23705, 26815, 30178, 33800, 37683,
};
/* log2(1 + i/256), Q16. */
static const u16 log2_frac[256] = {
    0, 369, 736, 1102, 1466, 1829, 2190, 2551, 2909, 3267, 3623, 3978,
    4331, 4683, 5034, 5384, 5732, 6079, 6425, 6769, 7112, 7454, 7795, 8134,
    8473, 8810, 9146, 9480, 9814, 10146, 10477, 10807, 11136, 11464, 11791, 12116,
    12440, 12764, 13086, 13407, 13727, 14046, 14363, 14680, 14996, 15310, 15624, 15937,
    16248, 16559, 16868, 17177, 17484, 17791, 18096, 18401, 18704, 19007, 19308, 19609,
    19909, 20207, 20505, 20802, 21098, 21393, 21687, 21980, 22272, 22564, 22854, 23144,
    23433, 23720, 24007, 24293, 24579, 24863, 25146, 25429, 25711, 25992, 26272, 26551,
    26830, 27108, 27384, 27660, 27936, 28210, 28484, 28757, 29029, 29300, 29571, 29840,
    30109, 30378, 30645, 30912, 31178, 31443, 31707, 31971, 32234, 32496, 32758, 33019,
    33279, 33538, 33797, 34055, 34312, 34569, 34825, 35080, 35334, 35588, 35841, 36094,
    36346, 36597, 36847, 37097, 37346, 37595, 37842, 38090, 38336, 38582, 38827, 39072,
    39316, 39559, 39802, 40044, 40286, 40527, 40767, 41006, 41246, 41484, 41722, 41959,
    42196, 42432, 42667, 42902, 43137, 43370, 43603, 43836, 44068, 44300, 44530, 44761,
    44990, 45220, 45448, 45676, 45904, 46131, 46357, 46583, 46809, 47034, 47258, 47482,
    47705, 47928, 48150, 48372, 48593, 48813, 49034, 49253, 49472, 49691, 49909, 50127,
    50344, 50560, 50776, 50992, 51207, 51422, 51636, 51850, 52063, 52276, 52488, 52700,
    52911, 53122, 53332, 53542, 53751, 53960, 54169, 54377, 54584, 54791, 54998, 55204,
    55410, 55615, 55820, 56025, 56229, 56432, 56635, 56838, 57040, 57242, 57443, 57644,
    57845, 58045, 58245, 58444, 58643, 58841, 59039, 59237, 59434, 59631, 59827, 60023,
    60219, 60414, 60609, 60803, 60997, 61190, 61384, 61576, 61769, 61961, 62152, 62343,
    62534, 62725, 62915, 63104, 63294, 63483, 63671, 63859, 64047, 64234, 64421, 64608,
    64794, 64980, 65166, 65351,
};
/* 2^(i/256) - 1, Q16. */
static const u16 exp2_frac[256] = {
    0, 178, 356, 535, 714, 893, 1073, 1254, 1435, 1617, 1799, 1981,
    2164, 2348, 2532, 2716, 2902, 3087, 3273, 3460, 3647, 3834, 4022, 4211,
    4400, 4590, 4780, 4971, 5162, 5353, 5546, 5738, 5932, 6125, 6320, 6514,
    6710, 6906, 7102, 7299, 7496, 7694, 7893, 8092, 8292, 8492, 8693, 8894,
    9096, 9298, 9501, 9704, 9908, 10113, 10318, 10524, 10730, 10937, 11144, 11352,
    11560, 11769, 11979, 12189, 12400, 12611, 12823, 13036, 13249, 13462, 13676, 13891,
    14106, 14322, 14539, 14756, 14974, 15192, 15411, 15630, 15850, 16071, 16292, 16514,
    16737, 16960, 17183, 17408, 17633, 17858, 18084, 18311, 18538, 18766, 18995, 19224,
    19454, 19684, 19915, 20147, 20379, 20612, 20846, 21080, 21315, 21550, 21786, 22023,
    22260, 22498, 22737, 22977, 23216, 23457, 23698, 23940, 24183, 24426, 24670, 24915,
    25160, 25406, 25652, 25900, 26148, 26396, 26645, 26895, 27146, 27397, 27649, 27902,
    28155, 28409, 28664, 28919, 29175, 29432, 29690, 29948, 30207, 30466, 30727, 30988,
    31249, 31512, 31775, 32039, 32303, 32568, 32834, 33101, 33369, 33637, 33906, 34175,
    34446, 34717, 34988, 35261, 35534, 35808, 36083, 36359, 36635, 36912, 37190, 37468,
    37747, 38028, 38308, 38590, 38872, 39155, 39439, 39724, 40009, 40295, 40582, 40870,
    41158, 41448, 41738, 42029, 42320, 42613, 42906, 43200, 43495, 43790, 44087, 44384,
    44682, 44981, 45280, 45581, 45882, 46184, 46487, 46791, 47095, 47401, 47707, 48014,
    48322, 48631, 48940, 49251, 49562, 49874, 50187, 50500, 50815, 51131, 51447, 51764,
    52082, 52401, 52721, 53041, 53363, 53685, 54008, 54333, 54658, 54983, 55310, 55638,
    55966, 56296, 56626, 56957, 57289, 57622, 57956, 58291, 58627, 58964, 59301, 59640,
    59979, 60319, 60661, 61003, 61346, 61690, 62035, 62381, 62727, 63075, 63424, 63774,
    64124, 64476, 64828, 65182,
};
/* Disc edge P(r2) for r2 = q^2 = i/256, Q15 (step 8: t = (1 - q)/0.45, P = t^2 (3 - 2t)). */
static const u16 disc_q15[257] = {
    32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768,
    32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768,
    32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768,
    32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768,
    32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768,
    32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768,
    32768, 32768, 32768, 32768, 32768, 32768, 32766, 32753, 32729, 32694, 32647, 32591,
    32524, 32447, 32361, 32266, 32163, 32051, 31930, 31802, 31667, 31524, 31374, 31217,
    31054, 30884, 30709, 30528, 30341, 30148, 29951, 29749, 29541, 29330, 29114, 28893,
    28669, 28441, 28209, 27973, 27735, 27493, 27248, 27000, 26749, 26496, 26240, 25982,
    25722, 25460, 25195, 24929, 24661, 24392, 24121, 23848, 23575, 23300, 23024, 22747,
    22470, 22191, 21912, 21632, 21352, 21072, 20791, 20510, 20228, 19947, 19666, 19384,
    19103, 18823, 18542, 18262, 17982, 17703, 17425, 17147, 16870, 16593, 16318, 16043,
    15770, 15497, 15226, 14955, 14686, 14418, 14152, 13886, 13622, 13360, 13099, 12840,
    12582, 12326, 12072, 11819, 11568, 11319, 11072, 10826, 10583, 10342, 10102, 9865,
    9630, 9397, 9166, 8937, 8711, 8486, 8265, 8045, 7828, 7613, 7401, 7191,
    6984, 6779, 6577, 6377, 6181, 5986, 5795, 5606, 5419, 5236, 5055, 4877,
    4702, 4530, 4361, 4195, 4031, 3871, 3713, 3558, 3407, 3258, 3113, 2971,
    2831, 2695, 2562, 2432, 2306, 2182, 2062, 1945, 1831, 1721, 1613, 1510,
    1409, 1312, 1218, 1127, 1040, 956, 876, 799, 726, 656, 589, 526,
    466, 410, 358, 309, 264, 222, 183, 149, 118, 90, 66, 46,
    30, 17, 7, 2, 0,
};
/* Shoulder above the knee: 0.25 (1 - exp(-d / 0.25)) for d = x - 0.75 = i/256, Q18. */
static const u16 shoulder_q18[321] = {
    0, 1016, 2016, 3001, 3971, 4925, 5865, 6790, 7701, 8597, 9480, 10349,
    11205, 12047, 12876, 13693, 14497, 15288, 16067, 16834, 17589, 18332, 19064, 19784,
    20494, 21192, 21880, 22556, 23223, 23879, 24525, 25160, 25786, 26403, 27009, 27607,
    28195, 28774, 29344, 29905, 30457, 31001, 31536, 32063, 32582, 33093, 33596, 34091,
    34579, 35059, 35531, 35997, 36455, 36905, 37349, 37786, 38217, 38640, 39057, 39468,
    39872, 40270, 40661, 41047, 41427, 41800, 42168, 42531, 42887, 43238, 43584, 43925,
    44260, 44589, 44914, 45234, 45549, 45859, 46164, 46464, 46760, 47051, 47337, 47619,
    47897, 48171, 48440, 48705, 48966, 49223, 49476, 49725, 49970, 50211, 50449, 50683,
    50913, 51140, 51363, 51583, 51799, 52012, 52222, 52428, 52631, 52831, 53028, 53222,
    53413, 53601, 53786, 53968, 54148, 54324, 54498, 54669, 54838, 55003, 55167, 55327,
    55486, 55642, 55795, 55946, 56095, 56241, 56385, 56527, 56667, 56804, 56940, 57073,
    57204, 57333, 57460, 57586, 57709, 57830, 57950, 58067, 58183, 58297, 58409, 58520,
    58629, 58736, 58841, 58945, 59047, 59148, 59247, 59344, 59440, 59535, 59628, 59719,
    59810, 59898, 59986, 60072, 60156, 60240, 60322, 60403, 60482, 60561, 60638, 60714,
    60789, 60862, 60935, 61006, 61076, 61145, 61213, 61280, 61346, 61411, 61475, 61538,
    61600, 61661, 61721, 61780, 61839, 61896, 61952, 62008, 62063, 62117, 62170, 62222,
    62273, 62324, 62374, 62423, 62471, 62518, 62565, 62611, 62657, 62701, 62745, 62788,
    62831, 62873, 62914, 62955, 62995, 63034, 63073, 63111, 63149, 63186, 63222, 63258,
    63293, 63328, 63362, 63396, 63429, 63462, 63494, 63526, 63557, 63588, 63618, 63648,
    63677, 63706, 63734, 63762, 63790, 63817, 63843, 63870, 63895, 63921, 63946, 63970,
    63995, 64019, 64042, 64065, 64088, 64111, 64133, 64154, 64176, 64197, 64218, 64238,
    64258, 64278, 64298, 64317, 64336, 64354, 64373, 64391, 64408, 64426, 64443, 64460,
    64477, 64493, 64509, 64525, 64541, 64556, 64572, 64586, 64601, 64616, 64630, 64644,
    64658, 64671, 64685, 64698, 64711, 64724, 64736, 64749, 64761, 64773, 64785, 64796,
    64808, 64819, 64830, 64841, 64852, 64863, 64873, 64883, 64894, 64903, 64913, 64923,
    64932, 64942, 64951, 64960, 64969, 64978, 64986, 64995, 65003, 65012, 65020, 65028,
    65036, 65043, 65051, 65059, 65066, 65073, 65080, 65087, 65094,
};
/* Gaussian taps 0..6, sigma 1.25 cells, Q16, centre + 2 * sides = 65536 exactly. */
static const u32 gauss_q16[TAPS + 1] = {
    20918, 15188, 5815, 1174, 125, 7, 0,
};
/* 2 pi sigma^2, Q16. */
enum { AREA_Q16 = 643398 };
/* log2 of the tier gain E (RED LIGHT 1.0, MEDIUM 1.35, STRONG 1.7), Q16. */
static const u32 log2_gain[3] = {
    0, 28374, 50170,
};
/* tau = 0.2 in Q19 (floor); the lit test uses tau (1 + 1/256), above the engine's ~0.2 % error in h,
 * so no pixel the model leaves dark is written. Knee 0.75, green 0.06, blue 0.015 in Q24. */
enum { TAU_Q19 = 104857, LIT_Q19 = 105268, KNEE_Q24 = 12582912, GREEN_Q24 = 1006633, BLUE_Q24 = 251658 };
/* ---- END GENERATED TABLES ---- */

static u32 cell_px = 24, step_px = 6;

/* Analysis, blur and compositing never overlap, so they share the row buffers. */
static union {
    struct { u32 sum[MAX_COLUMNS]; s32 sx[MAX_COLUMNS], sy[MAX_COLUMNS]; } a;   /* one row of cells */
    struct {                                                                    /* Q29 row, pending h rows, */
        u32 column[MAX_COLUMNS]; u16 ring[RING][MAX_COLUMNS]; u32 any[MAX_ROWS / 32];   /* map rows not all 0 */
    } b;
    u32 words[3 * MAX_CELL / 4];                                                /* a tile row's frame words */
} work;
static u32 lane_words[FM_CINE_LANES - 1][3 * MAX_CELL / 4];   /* the other lanes' tile-row words */
static u32 frac_q16[2 * MAX_CELL];       /* bilinear fraction of pixel offset d from a tile's first cell centre */
enum { ENC_SHIFT = 13, ENC_BUCKETS = (1 << 24) >> ENC_SHIFT };
static unsigned char enc_start[ENC_BUCKETS + 1];   /* encode(): first code of each 2^-11 bucket of linear Q24 */
enum { SH_CODE = 224 };                  /* lin(code) < the knee below this code, so shoulder(lin(code)) = lin(code) */
static u32 sh_code[256 - SH_CODE];       /* shoulder(lin(code)) from SH_CODE up */

/* ---- Integer log2 / exp2 (Q16), table + linear interpolation: errors ~3e-6. ---- */

static s32 log2_q16(u32 x)                /* x >= 1 */
{
    u32 p = 31 - (u32)__builtin_clz(x), m = x << (31 - p), i = (m >> 23) & 255, f = (m >> 7) & 65535;
    u32 a = log2_frac[i], b = i < 255 ? log2_frac[i + 1] : 65536;
    return (s32)((p << 16) + a + (((b - a) * f + 32768) >> 16));
}

static u32 exp2_q16(s32 y)                /* round(2^(y / 65536)), saturating */
{
    s32 n = y >> 16;
    u32 f = (u32)y & 65535, i = f >> 8, a = exp2_frac[i], b = i < 255 ? exp2_frac[i + 1] : 65536;
    u32 m = 65536 + a + (((b - a) * (f & 255) + 128) >> 8), shift;   /* 2^frac, Q16 */
    if (n >= 16) {
        u64 v = n >= 32 ? ~0ull : (u64)m << (n - 16);
        return v > 0xffffffffu ? 0xffffffffu : (u32)v;
    }
    shift = (u32)(16 - n);
    return shift >= 18 ? 0 : (m + (1u << (shift - 1))) >> shift;
}

/* Frame reads (the camera's still plane is uncached: every load is a bus round trip). Loads go out in
 * groups of 8 (then 4) before any of them is used, so their round trips overlap instead of queueing
 * behind each use. Same words, same values: only the order of the loads changes. */
#define ISSUE4(a, b, c, d) __asm__ volatile("" : "+r"(a), "+r"(b), "+r"(c), "+r"(d))
#define ISSUE8(a, b, c, d, e, g, h, k) \
    __asm__ volatile("" : "+r"(a), "+r"(b), "+r"(c), "+r"(d), "+r"(e), "+r"(g), "+r"(h), "+r"(k))

static void gather(u32 *dst, const u32 *src, u32 n)
{
    for (; n >= 8; n -= 8, src += 8, dst += 8) {
        u32 a = src[0], b = src[1], c = src[2], d = src[3], e = src[4], g = src[5], h = src[6], k = src[7];
        ISSUE8(a, b, c, d, e, g, h, k);
        dst[0] = a; dst[1] = b; dst[2] = c; dst[3] = d; dst[4] = e; dst[5] = g; dst[6] = h; dst[7] = k;
    }
    if (n >= 4) {
        u32 a = src[0], b = src[1], c = src[2], d = src[3];
        ISSUE4(a, b, c, d);
        dst[0] = a; dst[1] = b; dst[2] = c; dst[3] = d;
        n -= 4; src += 4; dst += 4;
    }
    while (n--) *dst++ = *src++;
}

/* ---- Pass 1: sparse analysis and centroid splat into the map (Q13, <= 8: a cell takes at most ~4.4). ---- */

/* Luma of the pixel at x (even x: the word's Y0, odd: Y1). */
#define LUMA(w, x) (((w) >> (((x) & 1) << 3)) & 255)

/* One sample row of a row of cells: its nw * spc samples sit at x = step/2 + s step (s = bx spc + k), read 8
 * at a time (gather()'s reason). S, S * x-offset and S * oy go into the cell's sums; the integer sums are
 * the same in any order. */
static void sample_row(const u32 *row, u32 ns, u32 step, u32 spc, const s32 *okx, s32 oy, u32 *sum, s32 *sx, s32 *sy)
{
    u32 s, x = step / 2, k = 0, bx = 0, ys[8], i, m;
    for (s = 0; s < ns; s += m, x += m * step) {
        m = ns - s < 8 ? ns - s : 8;
        if (m == 8) {
            u32 x1 = x + step, x2 = x1 + step, x3 = x2 + step, x4 = x3 + step, x5 = x4 + step, x6 = x5 + step, x7 = x6 + step;
            u32 a = row[x >> 1], b = row[x1 >> 1], c = row[x2 >> 1], d = row[x3 >> 1];
            u32 e = row[x4 >> 1], g = row[x5 >> 1], h = row[x6 >> 1], q = row[x7 >> 1];
            ISSUE8(a, b, c, d, e, g, h, q);
            ys[0] = LUMA(a, x); ys[1] = LUMA(b, x1); ys[2] = LUMA(c, x2); ys[3] = LUMA(d, x3);
            ys[4] = LUMA(e, x4); ys[5] = LUMA(g, x5); ys[6] = LUMA(h, x6); ys[7] = LUMA(q, x7);
            /* y > 225 iff y + 30 >= 256: no bright sample in the 8 -> nothing to add, skip ahead. */
            if (!(((ys[0] + 30) | (ys[1] + 30) | (ys[2] + 30) | (ys[3] + 30) | (ys[4] + 30) | (ys[5] + 30) |
                   (ys[6] + 30) | (ys[7] + 30)) & 256)) {
                for (k += 8; k >= spc; k -= spc) ++bx;
                continue;
            }
        } else {
            for (i = 0; i < m; ++i) ys[i] = LUMA(row[(x + i * step) >> 1], x + i * step);
        }
        for (i = 0; i < m; ++i) {
            if (ys[i] > 225) {
                u32 v = source_q15[ys[i] - 226];
                sum[bx] += v;
                sx[bx] += (s32)v * okx[k];
                sy[bx] += (s32)v * oy;
            }
            if (++k == spc) { k = 0; ++bx; }
        }
    }
}

static void analyse(const struct fm_cine_frame *f, u16 *map, u32 nw, u32 nh)
{
    u32 cell = cell_px, step = step_px, spc = cell / step, n = spc * spc, by, bx, j, k, i;
    u32 *sum = work.a.sum;
    s32 *sx = work.a.sx, *sy = work.a.sy, okx[16];               /* spc <= 16 */
    for (k = 0; k < spc; ++k) okx[k] = (s32)(2 * (step / 2 + k * step) + 1) - (s32)cell;
    for (i = 0; i < nw * nh; ++i) map[i] = 0;
    for (by = 0; by < nh; ++by) {
        for (bx = 0; bx < nw; ++bx) { sum[bx] = 0; sx[bx] = sy[bx] = 0; }
        for (j = 0; j < spc; ++j) {
            /* Samples at in-cell offsets step/2 + k step (centred: 3, 9, 15, 21 at the default); okx, oy:
             * offsets from the cell centre, 1/(2 cell) cells. */
            u32 oj = step / 2 + j * step;
            const u32 *row = VIEW(f->data + (address)(by * cell + oj) * f->pitch, 2 * f->width);
            sample_row(row, nw * spc, step, spc, okx, (s32)(2 * oj + 1) - (s32)cell, sum, sx, sy);
        }
        /* The cell mean, deposited at its S-weighted centroid onto the four nearest cell centres. */
        for (bx = 0; bx < nw; ++bx) {
            u32 m, di, dj;
            s32 u, v, i0, j0;
            if (!sum[bx]) continue;
            m = (sum[bx] + n / 2) / n;
            u = (s32)(bx << 16) + (s32)(((s64)sx[bx] << 16) / ((s64)2 * cell * sum[bx]));
            v = (s32)(by << 16) + (s32)(((s64)sy[bx] << 16) / ((s64)2 * cell * sum[bx]));
            i0 = u >> 16; j0 = v >> 16;
            for (dj = 0; dj < 2; ++dj) {
                s32 jj = j0 + (s32)dj;
                u32 wv = dj ? (u32)v & 65535 : 65536 - ((u32)v & 65535);
                if (jj < 0 || jj >= (s32)nh || !wv) continue;
                for (di = 0; di < 2; ++di) {
                    s32 ii = i0 + (s32)di;
                    u32 wu = di ? (u32)u & 65535 : 65536 - ((u32)u & 65535), add, at;
                    if (ii < 0 || ii >= (s32)nw || !wu) continue;
                    add = (u32)(((u64)m * wu * wv + (1ull << 33)) >> 34);   /* Q15 * Q32 -> Q13 */
                    at = (u32)jj * nw + (u32)ii;
                    add += map[at];
                    map[at] = (u16)(add > 65535 ? 65535 : add);
                }
            }
        }
    }
}

/* ---- Pass 2: blur, gain, ^0.75 -> h (Q11) in place. Output rows wait in a ring until no later row
 * needs their input. ---- */

static u32 cell_h(u32 blur_q24, s32 log2_e)
{
    s32 l;
    u32 v;
    if (!blur_q24) return 0;
    l = log2_q16(blur_q24) - (24 << 16);                       /* log2 blur */
    v = exp2_q16(((l * 3) >> 2) + log2_e + (11 << 16));        /* E blur^0.75, Q11 */
    return v > 65535 ? 65535 : v;
}

static void blur(u16 *map, u32 nw, u32 nh, s32 log2_e)
{
    u32 *column = work.b.column, *any = work.b.any, r, x, k;
    /* Most cells are dark (0): rows of the map with nothing in them add nothing to column, and a cell whose
     * whole horizontal window of column is 0 blurs to exactly 0 (cell_h(0) = 0). */
    for (r = 0; r < (nh + 31) / 32; ++r) any[r] = 0;
    for (r = 0; r < nh; ++r) {
        const u16 *in = map + r * nw;
        for (x = 0; x < nw && !in[x]; ++x) {}
        if (x < nw) any[r >> 5] |= 1u << (r & 31);
    }
    for (r = 0; r < nh; ++r) {
        u32 lo = r > TAPS ? r - TAPS : 0, hi = r + TAPS < nh ? r + TAPS : nh - 1, scan = 0;
        s32 last = -1;                                         /* last nonzero column index below scan */
        u16 *out = work.b.ring[r % RING];
        for (x = 0; x < nw; ++x) column[x] = 0;
        for (k = lo; k <= hi; ++k) {                           /* Q13 * Q16: the sum stays < 2^32 */
            const u16 *in = map + k * nw;
            u32 w = gauss_q16[k > r ? k - r : r - k];
            if (!(any[k >> 5] >> (k & 31) & 1)) continue;
            for (x = 0; x < nw; ++x) column[x] += w * in[x];
        }
        for (x = 0; x < nw; ++x) {
            u32 a = x > TAPS ? x - TAPS : 0, b = x + TAPS < nw ? x + TAPS : nw - 1;
            u64 acc = 0, q24;
            for (; scan <= b; ++scan)
                if (column[scan]) last = (s32)scan;
            if (last < (s32)a) {                               /* column[a..b] all 0 */
                out[x] = 0;
                continue;
            }
            for (k = a; k <= b; ++k) acc += (u64)gauss_q16[k > x ? k - x : x - k] * column[k];
            q24 = (((acc + (1u << 20)) >> 21) * AREA_Q16 + 32768) >> 16;     /* Q45 -> Q24, times 2 pi s^2 */
            out[x] = (u16)cell_h(q24 > 0xffffffffu ? 0xffffffffu : (u32)q24, log2_e);
        }
        if (r >= TAPS) {
            const u16 *done = work.b.ring[(r - TAPS) % RING];
            u16 *to = map + (r - TAPS) * nw;
            for (x = 0; x < nw; ++x) to[x] = done[x];
        }
    }
    for (r = nh > TAPS ? nh - TAPS : 0; r < nh; ++r) {
        const u16 *done = work.b.ring[r % RING];
        u16 *to = map + r * nw;
        for (x = 0; x < nw; ++x) to[x] = done[x];
    }
}

/* ---- Pass 3: compositing, lit tiles only. ---- */

/* A: the peak h over the radius-4 disc of cells around (ci, cj); cells outside the grid count 0. */
static u32 peak(const u16 *map, u32 nw, u32 nh, u32 ci, u32 cj)
{
    static const unsigned char span[DISC + 1] = {4, 3, 3, 2, 0};   /* max |dx| with dx^2 + dy^2 <= 16 */
    u32 m = 0;
    s32 dy, dx;
    for (dy = -DISC; dy <= DISC; ++dy) {
        s32 y = (s32)ci + dy, w = span[dy < 0 ? -dy : dy];
        const u16 *row;
        if (y < 0 || y >= (s32)nh) continue;
        row = map + (u32)y * nw;
        for (dx = -w; dx <= w; ++dx) {
            s32 x = (s32)cj + dx;
            if (x >= 0 && x < (s32)nw && row[x] > m) m = row[x];
        }
    }
    return m;
}

static u32 bilinear(u32 left, u32 right, u32 fu)        /* Q27 ends, Q16 fraction -> Q19 */
{
    return (u32)(((u64)left * (65536 - fu) + (u64)right * fu) >> 24);
}

static u32 shoulder(u32 x)                             /* Q24: x below the knee, else 0.75 + 0.25 (1 - e^-4d); monotone */
{
    u32 d, i, a, b;
    if (x < KNEE_Q24) return x;
    d = x - KNEE_Q24;
    if (d >= 320u << 16) return KNEE_Q24 + ((u32)shoulder_q18[320] << 6);
    i = d >> 16; a = shoulder_q18[i]; b = shoulder_q18[i + 1];
    return KNEE_Q24 + ((a + (((b - a) * ((d >> 8) & 255) + 128) >> 8)) << 6);
}

/* Nearest code of linear Q24 x in [0, 1]: the largest code with lin_half[2 code - 1] <= x (0 if none).
 * enc_start[x >> ENC_SHIFT] is that code for the bucket's first value, a lower bound for every x in the
 * bucket; at most 8 steps up (near black), mostly 0 or 1. */
static u32 encode(u32 x)
{
    u32 code = enc_start[x >> ENC_SHIFT];
    while (code < 255 && lin_half[2 * code + 1] <= x) ++code;
    return code;
}

static void encode_init(void)
{
    u32 b, code;
    for (code = 0; code < 256 - SH_CODE; ++code) sh_code[code] = shoulder(lin_half[2 * (SH_CODE + code)]);
    code = 0;
    for (b = 0; b <= ENC_BUCKETS; ++b) {
        while (code < 255 && lin_half[2 * code + 1] <= b << ENC_SHIFT) ++code;
        enc_start[b] = (unsigned char)code;
    }
}

static u32 clamp_code(s32 v) { return v < 0 ? 0 : v > 255 ? 255 : (u32)v; }

/* One colour channel of a lit pixel: its code before (v_q16 >> 16, clamped) and the code change after adding
 * linear light add (Q24). Continuous shoulder: x + sh(x + add) - sh(x), so the added light alone is
 * compressed and a vanishing add gives the pixel back (lin(code) encodes to code): no step at the disc edge. */
static inline __attribute__((always_inline)) s32 channel(s32 v_q16, u32 add)
{
    u32 code = clamp_code(v_q16 >> 16), x = lin_half[2 * code], t = x + add, v;
    if (t < KNEE_Q24) v = t;                                   /* both below the knee: x + t - x */
    else v = x + shoulder(t) - (code < SH_CODE ? x : sh_code[code - SH_CODE]);
    return (s32)encode(v > 1u << 24 ? 1u << 24 : v) - (s32)code;
}

/* One lit pixel (h > tau (1 + 1/256), a >= h, both Q19; la = log2 a, Q16): its new luma. kr, kg, kb: the word's
 * chroma terms of R, G, B (Q16, with the rounding half). The colour goes back as a difference (Y' = Y +
 * conv(R' - R, ...), equal to conv(R', G', B') in exact arithmetic, without round-trip noise); the pixel's
 * code changes are added to dsum (R, G, B), whose Cb, Cr conversion is linear, so done once per word. */
static inline __attribute__((always_inline)) u32 shade(u32 y, s32 kr, s32 kg, s32 kb, u32 h, s32 la, s32 log2_tau, s32 *dsum)
{
    s32 den = la - log2_tau, y16 = (s32)y << 16, dr, dg, db;
    u32 num = (u32)(la - log2_q16(h)), r2, p, hf, hk, sq;
    if (den <= 0) {
        r2 = 0;
    } else if (num >= (u32)den) {
        return y;                                              /* r2 >= 1: P = 0, nothing added */
    } else {                                                   /* r2 = num / den, Q16 */
        r2 = num < 65536 ? (num << 16) / (u32)den : (u32)(((u64)num << 16) / (u32)den);
    }
    {
        u32 i = r2 >> 8, f = r2 & 255;
        p = disc_q15[i] - (((u32)(disc_q15[i] - disc_q15[i + 1]) * f + 128) >> 8);
    }
    hf = (u32)(((u64)h * p) >> 10);                            /* h P, Q24 */
    hk = hf < 3u << 24 ? hf : 3u << 24;
    sq = (u32)(((u64)hk * hk) >> 24);
    dr = channel(y16 + kr, hf);
    dg = channel(y16 + kg, (u32)(((u64)sq * GREEN_Q24) >> 24));
    db = channel(y16 + kb, (u32)((((u64)sq * hk) >> 24) * BLUE_Q24 >> 24));
    dsum[0] += dr; dsum[1] += dg; dsum[2] += db;
    return clamp_code((s32)y + ((19595 * dr + 38470 * dg + 7471 * db + 32768) >> 16));
}

/* A word of the tile row (hl, hr; pixels x, x + 1) has light. */
#define WORD_LIT(x) (bilinear(hl, hr, frac_q16[(x) - left]) > LIT_Q19 || bilinear(hl, hr, frac_q16[(x) + 1 - left]) > LIT_Q19)

static void composite_init(void)
{
    u32 cell = cell_px, d;
    encode_init();
    for (d = 0; d < 2 * cell; ++d) {
        u32 v = ((2 * d + 1) << 15) / cell;
        frac_q16[d] = v > 65536 ? 65536 : v;
    }
}

/* Tile rows [t0, t1) (of nh + 1). They cover disjoint frame rows and only read the map and the tables
 * composite_init filled, so any split over callers gives the same bytes; words: the caller's own buffer. */
static u32 composite_rows(const struct fm_cine_frame *f, const u16 *map, u32 nw, u32 nh, u32 t0, u32 t1, u32 *words)
{
    u32 cell = cell_px, half = cell / 2, ti, tj, lit = 0, a_last = 0;       /* a_last 0: no a is 0 */
    s32 log2_tau = log2_q16(TAU_Q19), la_last = 0;
    /* Tile (ti, tj) spans the pixels between the centres of cell rows ti-1, ti and columns tj-1, tj
     * (edge-clamped; the last tiles run to the frame's edge). */
    for (ti = t0; ti < t1; ++ti) {
        u32 r0 = ti ? ti - 1 : 0, r1 = ti < nh ? ti : nh - 1, top = ti * cell - half;   /* top wraps for ti 0 */
        u32 ys = ti ? top : 0, ye = ti < nh ? ti * cell + half : f->height;
        u32 prev = 0, pa01 = 0, pa11 = 0;                       /* tile tj - 1 lit, and its right peaks */
        for (tj = 0; tj <= nw; ++tj) {
            u32 c0 = tj ? tj - 1 : 0, c1 = tj < nw ? tj : nw - 1, left = tj * cell - half;
            u32 xs = tj ? left : 0, xe = tj < nw ? tj * cell + half : f->width, y, was = prev;
            u32 h00 = map[r0 * nw + c0], h01 = map[r0 * nw + c1], h10 = map[r1 * nw + c0], h11 = map[r1 * nw + c1];
            u32 a00, a01, a10, a11, hmax = h00;
            if (h01 > hmax) hmax = h01;
            if (h10 > hmax) hmax = h10;
            if (h11 > hmax) hmax = h11;
            prev = 0;
            if (hmax << 8 <= LIT_Q19) continue;                 /* bilinear h <= the corners' max: dark tile */
            ++lit;
            if (was) {                                         /* c0 is the previous tile's c1 */
                a00 = pa01; a10 = pa11;
            } else {
                a00 = peak(map, nw, nh, r0, c0); a10 = peak(map, nw, nh, r1, c0);
            }
            a01 = peak(map, nw, nh, r0, c1); a11 = peak(map, nw, nh, r1, c1);
            prev = 1; pa01 = a01; pa11 = a11;
            for (y = ys; y < ye; ++y) {
                u32 fv = frac_q16[y - top], gv = 65536 - fv, x, wa = xe, wb = xs, i;
                u32 hl = h00 * gv + h10 * fv, hr = h01 * gv + h11 * fv;      /* Q27 */
                u32 al = a00 * gv + a10 * fv, ar = a01 * gv + a11 * fv;
                u32 *row = (u32 *)(void *)(f->data + (address)y * f->pitch);
                /* The words with light, [wa, wb), are read in one batch, the others not at all. h is monotone
                 * along a tile row (linear in the nondecreasing fu, then floored), so they are one run at an
                 * end: light at both ends means every word, light at neither means none. */
                u32 lit_first = WORD_LIT(xs), lit_last = WORD_LIT(xe - 2);
                if (lit_first && lit_last) {
                    wa = xs; wb = xe;
                } else if (!lit_first && !lit_last) {
                    continue;
                } else {
                    for (x = xs; x < xe; x += 2)
                        if (WORD_LIT(x)) {
                            if (wa == xe) wa = x;
                            wb = x + 2;
                        }
                }
                gather(words, VIEW(row + (wa >> 1), (wb - wa) * 2), (wb - wa) >> 1);
                for (x = wa, i = 0; x < wb; x += 2, ++i) {
                    u32 fu0 = frac_q16[x - left], fu1 = frac_q16[x + 1 - left];
                    u32 h0 = bilinear(hl, hr, fu0), h1 = bilinear(hl, hr, fu1), w = words[i], y0, y1;
                    s32 dcb, dcr, kr, kg, kb, cb, cr, dsum[3] = {0, 0, 0};   /* code changes, both pixels */
                    if (h0 <= LIT_Q19 && h1 <= LIT_Q19) continue;    /* no light: not written */
                    y0 = w & 255; y1 = (w >> 8) & 255;
                    dcb = (s32)((w >> 16) & 255) - 128; dcr = (s32)(w >> 24) - 128;
                    kr = 91881 * dcr + 32768;
                    kg = -22554 * dcb - 46802 * dcr + 32768;
                    kb = 116130 * dcb + 32768;
                    if (h0 > LIT_Q19) {
                        u32 a = bilinear(al, ar, fu0);
                        if (a < h0) a = h0;
                        if (a != a_last) { a_last = a; la_last = log2_q16(a); }
                        y0 = shade(y0, kr, kg, kb, h0, la_last, log2_tau, dsum);
                    }
                    if (h1 > LIT_Q19) {
                        u32 a = bilinear(al, ar, fu1);
                        if (a < h1) a = h1;
                        if (a != a_last) { a_last = a; la_last = log2_q16(a); }
                        y1 = shade(y1, kr, kg, kb, h1, la_last, log2_tau, dsum);
                    }
                    cb = -11059 * dsum[0] - 21709 * dsum[1] + 32768 * dsum[2];    /* Q16 */
                    cr = 32768 * dsum[0] - 27439 * dsum[1] - 5329 * dsum[2];
                    row[x >> 1] = y0 | y1 << 8 | clamp_code(dcb + 128 + ((cb + 65536) >> 17)) << 16 |
                        clamp_code(dcr + 128 + ((cr + 65536) >> 17)) << 24;
                }
            }
        }
    }
    return lit;
}

/* ---- API ---- */

int fm_cine_set_geometry(unsigned cell, unsigned step)
{
    if (cell < 4 || cell > MAX_CELL || (cell & 3) || !step || cell % step || cell / step > 16)
        return FM_CINE_EINVAL;
    cell_px = cell;
    step_px = step;
    return 0;
}

uint32_t fm_cine_cells_needed(uint32_t width, uint32_t height)
{
    return (width / cell_px) * (height / cell_px);
}

static struct fm_cine_frame run_frame;   /* fm_cine_prepare -> fm_cine_composite */
static const u16 *run_map;
static u32 run_nw, run_nh;

int fm_cine_prepare(const struct fm_cine_frame *f, unsigned tier, uint16_t *map, uint32_t map_cells)
{
    u32 nw, nh, cells, span;
    address a, m;
    if (!f || !f->data || ((address)f->data & 3) || f->width < 2 || f->width > 8192 || (f->width & 1) ||
        !f->height || f->height > 8192 || (f->pitch & 3) || f->pitch < 2 * f->width || f->pitch > 65536 ||
        tier < FM_CINE_TIER_LIGHT || tier > FM_CINE_TIER_STRONG || !map || ((address)map & 1))
        return FM_CINE_EINVAL;
    span = (f->height - 1) * f->pitch + 2 * f->width;           /* bytes the frame covers */
    a = (address)f->data;
    m = (address)map;
    nw = f->width / cell_px;
    nh = f->height / cell_px;
    cells = nw * nh;
    if (a > ~(address)0 - span || m > ~(address)0 - 2 * (address)cells) return FM_CINE_EINVAL;
    if (cells > map_cells) return FM_CINE_ENOMEM;
    if (nw > MAX_COLUMNS) return FM_CINE_E2BIG;
    if (cells && m < a + span && a < m + 2 * (address)cells) return FM_CINE_EINVAL;
    if (!cells) return 0;
    analyse(f, map, nw, nh);
    blur(map, nw, nh, (s32)log2_gain[tier - 1]);
    composite_init();
    run_frame = *f;
    run_map = map;
    run_nw = nw;
    run_nh = nh;
    return (int)(nh + 1);
}

uint32_t fm_cine_composite(uint32_t first, uint32_t count, unsigned lane)
{
    u32 end = first + count > run_nh + 1 ? run_nh + 1 : first + count;
    if (first >= end || lane >= FM_CINE_LANES) return 0;
    return composite_rows(&run_frame, run_map, run_nw, run_nh, first, end, lane ? lane_words[lane - 1] : work.words);
}

int fm_cine_apply(const struct fm_cine_frame *f, unsigned tier, uint16_t *map, uint32_t map_cells)
{
    int rows = fm_cine_prepare(f, tier, map, map_cells);
    return rows > 0 ? (int)fm_cine_composite(0, (u32)rows, 0) : rows;
}
