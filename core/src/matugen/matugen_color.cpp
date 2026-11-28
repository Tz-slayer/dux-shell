#include "matugen/matugen_color.hpp"

#include "ipc/json_codec.hpp"

#include <QDir>
#include <QImage>
#include <QImageReader>
#include <QTemporaryFile>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numeric>
#include <unordered_map>
#include <vector>

namespace dms::matugen {

namespace {

constexpr double kPi = 3.14159265358979323846;

double normalizeDeg(double deg) {
    if (deg >= 0.0 && deg <= 360.0) {
        return deg;
    }
    double r = std::fmod(deg, 360.0);
    return r < 0.0 ? r + 360.0 : r;
}

int normalizeDegInt(int deg) {
    int r = deg % 360;
    return r < 0 ? r + 360 : r;
}

double normalizeRad(double rad) {
    constexpr double kTwoPi = 2.0 * kPi;
    double r = std::fmod(rad, kTwoPi);
    return r < 0.0 ? r + kTwoPi : r;
}

double diffDeg(double a, double b) {
    return 180.0 - std::abs(std::abs(normalizeDeg(a) - normalizeDeg(b)) - 180.0);
}

double rotDir(double from, double to) {
    return normalizeDeg(to - from) <= 180.0 ? 1.0 : -1.0;
}

double linearized100(uint8_t component) {
    const double normalized = static_cast<double>(component) / 255.0;
    if (normalized <= 0.040449936) {
        return normalized / 12.92 * 100.0;
    }
    return std::pow((normalized + 0.055) / 1.055, 2.4) * 100.0;
}

uint8_t delinearized100(double component) {
    const double normalized = std::clamp(component / 100.0, 0.0, 1.0);
    const double delinearized =
        (normalized <= 0.0031308) ? (normalized * 12.92) : (1.055 * std::pow(normalized, 1.0 / 2.4) - 0.055);
    return static_cast<uint8_t>(std::clamp<long>(std::lround(delinearized * 255.0), 0L, 255L));
}

double labF(double t) {
    constexpr double kDelta = 216.0 / 24389.0;
    constexpr double kKappa = 24389.0 / 27.0;
    return (t > kDelta) ? std::cbrt(t) : (kKappa * t + 16.0) / 116.0;
}

double labInvF(double ft) {
    constexpr double kKappa = 24389.0 / 27.0;
    constexpr double kDelta = 216.0 / 24389.0;
    const double ft3 = ft * ft * ft;
    return (ft3 > kDelta) ? ft3 : (116.0 * ft - 16.0) / kKappa;
}

struct LabColor {
    double L = 0.0;
    double a = 0.0;
    double b = 0.0;
};

void argbToXyz(uint32_t argb, double& x, double& y, double& z) {
    const double r = linearized100(static_cast<uint8_t>((argb >> 16) & 0xFF));
    const double g = linearized100(static_cast<uint8_t>((argb >> 8) & 0xFF));
    const double b = linearized100(static_cast<uint8_t>(argb & 0xFF));
    // Material Color Utilities RGB_TO_XYZ matrix on [0..100] linear channels.
    x = 0.41233895 * r + 0.35762064 * g + 0.18051042 * b;
    y = 0.2126 * r + 0.7152 * g + 0.0722 * b;
    z = 0.01932141 * r + 0.11916382 * g + 0.95034478 * b;
}

LabColor argbToLab(uint32_t argb) {
    double x, y, z;
    argbToXyz(argb, x, y, z);
    const double fx = labF(x / 95.047);
    const double fy = labF(y / 100.0);
    const double fz = labF(z / 108.883);
    return LabColor{
        .L = 116.0 * fy - 16.0,
        .a = 500.0 * (fx - fy),
        .b = 200.0 * (fy - fz),
    };
}

uint32_t labToArgb(double L, double a, double b) {
    const double fy = (L + 16.0) / 116.0;
    const double fx = a / 500.0 + fy;
    const double fz = fy - b / 200.0;
    const double x = 95.047 * labInvF(fx);
    const double y = 100.000 * labInvF(fy);
    const double z = 108.883 * labInvF(fz);

    const double rLin = 3.2413774792388685 * x - 1.5376652402851851 * y - 0.49885366846268053 * z;
    const double gLin = -0.9691452513005321 * x + 1.8758853451067872 * y + 0.04156585616912061 * z;
    const double bLin = 0.05562093689691305 * x - 0.20395524564742123 * y + 1.0571799111220335 * z;
    return 0xFF000000u | (static_cast<uint32_t>(delinearized100(rLin)) << 16) |
           (static_cast<uint32_t>(delinearized100(gLin)) << 8) | static_cast<uint32_t>(delinearized100(bLin));
}

// Material CAM16 DefaultEnvironment (WhitePointD65, Yb=18.41865185, La=11.72567795, surround=2).
struct Cam16Consts {
    double c = 0.69;
    double nc = 1.0;
    double n = 0.18418651851244416;
    double nbb = 1.0169191804458755;
    double ncb = 1.0169191804458755;
    double aw = 29.980997194447333;
    double fl = 0.3884814537800353;
    double z = 1.909169568483652;
    double rgbD[3] = {1.02117770275752, 0.9863077294280124, 0.9339605082802299};

    Cam16Consts() {
        const double y50 = yFromLstar(50.0);
        const double la = (200.0 / kPi) * y50 / 100.0;
        const double rW = 0.401288 * 95.047 + 0.650173 * 100.0 - 0.051461 * 108.883;
        const double gW = -0.250268 * 95.047 + 1.204414 * 100.0 + 0.045854 * 108.883;
        const double bW = -0.002079 * 95.047 + 0.048952 * 100.0 + 0.953127 * 108.883;
        const double f = 1.0;
        c = 0.69;
        nc = f;
        double d = f * (1.0 - (1.0 / 3.6) * std::exp((-la - 42.0) / 92.0));
        d = std::clamp(d, 0.0, 1.0);
        rgbD[0] = d * (100.0 / rW) + 1.0 - d;
        rgbD[1] = d * (100.0 / gW) + 1.0 - d;
        rgbD[2] = d * (100.0 / bW) + 1.0 - d;
        const double k = 1.0 / (5.0 * la + 1.0);
        const double k4 = k * k * k * k;
        const double k4f = 1.0 - k4;
        fl = k4 * la + 0.1 * k4f * k4f * std::cbrt(5.0 * la);
        n = y50 / 100.0;
        z = 1.48 + std::sqrt(n);
        nbb = 0.725 / std::pow(n, 0.2);
        ncb = nbb;
        auto adapt = [&](double x) {
            const double af = std::pow(fl * std::abs(x) / 100.0, 0.42);
            return 400.0 * af / (af + 27.13);
        };
        const double ra = adapt(rgbD[0] * rW);
        const double ga = adapt(rgbD[1] * gW);
        const double ba = adapt(rgbD[2] * bW);
        aw = (2.0 * ra + ga + 0.05 * ba) * nbb;
    }

    double adapt(double x) const {
        const double af = std::pow(fl * std::abs(x) / 100.0, 0.42);
        return (x < 0 ? -1.0 : 1.0) * 400.0 * af / (af + 27.13);
    }
};

const Cam16Consts& cam16Consts() {
    static const Cam16Consts k;
    return k;
}

HctColor cam16HctFromXyz(double x, double y, double z) {
    const auto& k = cam16Consts();
    const double rT = 0.401288 * x + 0.650173 * y - 0.051461 * z;
    const double gT = -0.250268 * x + 1.204414 * y + 0.045854 * z;
    const double bT = -0.002079 * x + 0.048952 * y + 0.953127 * z;

    const double rA = k.adapt(k.rgbD[0] * rT);
    const double gA = k.adapt(k.rgbD[1] * gT);
    const double bA = k.adapt(k.rgbD[2] * bT);

    const double a = (11.0 * rA - 12.0 * gA + bA) / 11.0;
    const double b = (rA + gA - 2.0 * bA) / 9.0;
    const double u = (20.0 * rA + 20.0 * gA + 21.0 * bA) / 20.0;
    const double p2 = (40.0 * rA + 20.0 * gA + bA) / 20.0;

    const double hue = normalizeDeg(std::atan2(b, a) * (180.0 / kPi));
    const double ac = p2 * k.nbb;
    const double j = 100.0 * std::pow(std::max(0.0, ac / k.aw), k.c * k.z);
    const double huePrime = (hue < 20.14) ? (hue + 360.0) : hue;
    const double eHue = 0.25 * (std::cos(huePrime * kPi / 180.0 + 2.0) + 3.8);
    const double p1 = (50000.0 / 13.0) * eHue * k.nc * k.ncb;
    const double t = p1 * std::hypot(a, b) / (u + 0.305);
    const double alpha = std::pow(t, 0.9) * std::pow(1.64 - std::pow(0.29, k.n), 0.73);
    const double chroma = alpha * std::sqrt(j / 100.0);
    const double tone = lstarFromY(y);
    return HctColor{hue, chroma, tone};
}

// ---------- Material Exact HCT Solver (port of dux-go/material/color/hct_solver.go) ----------

struct Vec3 {
    double v[3] = {0.0, 0.0, 0.0};
    double operator[](size_t i) const { return v[i]; }
    double& operator[](size_t i) { return v[i]; }
};

constexpr double kScaledDiscountFromLinRgb[3][3] = {
    {0.001200833568784504, 0.002389694492170889, 0.0002795742885861124},
    {0.0005891086651375999, 0.0029785502573438758, 0.0003270666104008398},
    {0.00010146692491640572, 0.0005364214359186694, 0.0032979401770712076},
};

constexpr double kLinrgbFromScaledDiscount[3][3] = {
    {1373.2198709594231, -1100.4251190754821, -7.278681089101213},
    {-271.815969077903, 559.6580465940733, -32.46047482791194},
    {1.9622899599665666, -57.173814538844006, 308.7233197812385},
};

constexpr double kYFromLinRgb[3] = {0.2126, 0.7152, 0.0722};

constexpr double kCriticalPlanes[255] = {
    0.015176349177441876, 0.045529047532325624, 0.07588174588720938,
    0.10623444424209313,  0.13658714259697685,  0.16693984095186062,
    0.19729253930674434,  0.2276452376616281,   0.2579979360165119,
    0.28835063437139563,  0.3188300904430532,   0.350925934958123,
    0.3848314933096426,   0.42057480301049466,  0.458183274052838,
    0.4976837250274023,   0.5391024159806381,   0.5824650784040898,
    0.6277969426914107,   0.6751227633498623,   0.7244668422128921,
    0.775853049866786,    0.829304845476233,    0.8848452951698498,
    0.942497089126609,    1.0022825574869039,   1.0642236851973577,
    1.1283421258858297,   1.1946592148522128,   1.2631959812511864,
    1.3339731595349034,   1.407011200216447,    1.4823302800086415,
    1.5599503113873272,   1.6398909516233677,   1.7221716113234105,
    1.8068114625156377,   1.8938294463134073,   1.9832442801866852,
    2.075074464868551,    2.1693382909216234,   2.2660538449872063,
    2.36523901573795,     2.4669114995532007,   2.5710888059345764,
    2.6777882626779785,   2.7870270208169257,   2.898822059350997,
    3.0131901897720907,   3.1301480604002863,   3.2497121605402226,
    3.3718988244681087,   3.4967242352587946,   3.624204428461639,
    3.754355295633311,    3.887192587735158,    4.022731918402185,
    4.160988767090289,    4.301978482107941,    4.445716283538092,
    4.592217266055746,    4.741496401646282,    4.893568542229298,
    5.048448422192488,    5.20615066083972,     5.3666897647573375,
    5.5300801301023865,   5.696336044816294,    5.865471690767354,
    6.037501145825082,    6.212438385869475,    6.390297286737924,
    6.571091626112461,    6.7548350853498045,   6.941541251256611,
    7.131223617812143,    7.323895587840543,    7.5195704746346665,
    7.7182615035334345,   7.919981813454504,    8.124744458384042,
    8.332562408825165,    8.543448553206703,    8.757415699253682,
    8.974476575321063,    9.194643831691977,    9.417930041841839,
    9.644347703669503,    9.873909240696694,    10.106627003236781,
    10.342513269534024,   10.58158024687427,    10.8238400726681,
    11.069304815507364,   11.317986476196008,   11.569896988756009,
    11.825048221409341,   12.083451977536606,   12.345119996613247,
    12.610063955123938,   12.878295467455942,   13.149826086772048,
    13.42466730586372,    13.702830557985108,   13.984327217668513,
    14.269168601521828,   14.55736596900856,    14.848930523210871,
    15.143873411576273,   15.44220572664832,    15.743938506781891,
    16.04908273684337,    16.35764934889634,    16.66964922287304,
    16.985093187232053,   17.30399201960269,    17.62635644741625,
    17.95219714852476,    18.281524751807332,   18.614349837764564,
    18.95068293910138,    19.290534541298456,   19.633915083172692,
    19.98083495742689,    20.331304511189067,   20.685334046541502,
    21.042933821039977,   21.404114048223256,   21.76888489811322,
    22.137256497705877,   22.50923893145328,    22.884842241736916,
    23.264076429332462,   23.6469514538663,     24.033477234264016,
    24.42366364919083,    24.817520537484558,   25.21505769858089,
    25.61628489293138,    26.021211842414342,   26.429848230738664,
    26.842203703840827,   27.258287870275353,   27.678110301598522,
    28.10168053274597,    28.529008062403893,   28.96010235337422,
    29.39497283293396,    29.83362889318845,    30.276079891419332,
    30.722335150426627,   31.172403958865512,   31.62629557157785,
    32.08401920991837,    32.54558406207592,    33.010999283389665,
    33.4802739966603,     33.953417292456834,   34.430438229418264,
    34.911345834551085,   35.39614910352207,    35.88485700094671,
    36.37747846067349,    36.87402238606382,    37.37449765026789,
    37.87891309649659,    38.38727753828926,    38.89959975977785,
    39.41588851594697,    39.93615253289054,    40.460400508064545,
    40.98864111053629,    41.520882981230194,   42.05713473317016,
    42.597404951718396,   43.141702194811224,   43.6900349931913,
    44.24241185063697,    44.798841244188324,   45.35933162437017,
    45.92389141541209,    46.49252901546552,    47.065252796817916,
    47.64207110610409,    48.22299226451468,    48.808024568002054,
    49.3971762874833,     49.9904556690408,     50.587870934119984,
    51.189430279724725,   51.79514187861014,    52.40501387947288,
    53.0190544071392,     53.637271562750364,   54.259673423945976,
    54.88626804504493,    55.517063457223934,   56.15206766869424,
    56.79128866487574,    57.43473440856916,    58.08241284012621,
    58.734331877617365,   59.39049941699807,    60.05092333227251,
    60.715611475655585,   61.38457167773311,    62.057811747619894,
    62.7353394731159,     63.417162620860914,   64.10328893648692,
    64.79372614476921,    65.48848194977529,    66.18756403501224,
    66.89098006357258,    67.59873767827808,    68.31084450182222,
    69.02730813691093,    69.74813616640164,    70.47333615344107,
    71.20291564160104,    71.93688215501312,    72.67524319850172,
    73.41800625771542,    74.16517879925733,    74.9167682708136,
    75.67278210128072,    76.43322770089146,    77.1981124613393,
    77.96744375590167,    78.74122893956174,    79.51947534912904,
    80.30219030335869,    81.08938110306934,    81.88105503125999,
    82.67721935322541,    83.4778813166706,     84.28304815182372,
    85.09272707154808,    85.90692527145302,    86.72564993000343,
    87.54890820862819,    88.3767072518277,     89.2090541872801,
    90.04595612594655,    90.88742016217518,    91.73345337380438,
    92.58406282226491,    93.43925555268066,    94.29903859396902,
    95.16341895893969,    96.03240364439274,    96.9059996312159,
    97.78421388448044,    98.6670533535366,     99.55452497210776,
};

Vec3 mul3x3(const double m[3][3], Vec3 v) {
    return Vec3{{
        m[0][0] * v[0] + m[0][1] * v[1] + m[0][2] * v[2],
        m[1][0] * v[0] + m[1][1] * v[1] + m[1][2] * v[2],
        m[2][0] * v[0] + m[2][1] * v[1] + m[2][2] * v[2],
    }};
}

double trueDelinearized(double rgbComponent) {
    const double normalized = rgbComponent / 100.0;
    const double delinearized =
        (normalized <= 0.0031308) ? (normalized * 12.92) : (1.055 * std::pow(normalized, 1.0 / 2.4) - 0.055);
    return delinearized * 255.0;
}

double solverChromaticAdaptation(double component) {
    const double af = std::pow(std::abs(component), 0.42);
    const double sign = (component < 0.0) ? -1.0 : ((component > 0.0) ? 1.0 : 0.0);
    return sign * 400.0 * af / (af + 27.13);
}

double solverInverseChromaticAdaptation(double adapted) {
    const double adaptedAbs = std::abs(adapted);
    const double base = std::max(0.0, 27.13 * adaptedAbs / (400.0 - adaptedAbs));
    const double sign = (adapted < 0.0) ? -1.0 : ((adapted > 0.0) ? 1.0 : 0.0);
    return sign * std::pow(base, 1.0 / 0.42);
}

double solverHueOf(Vec3 linrgb) {
    const Vec3 sd = mul3x3(kScaledDiscountFromLinRgb, linrgb);
    const double rA = solverChromaticAdaptation(sd[0]);
    const double gA = solverChromaticAdaptation(sd[1]);
    const double bA = solverChromaticAdaptation(sd[2]);
    const double a = (11.0 * rA - 12.0 * gA + bA) / 11.0;
    const double b = (rA + gA - 2.0 * bA) / 9.0;
    return std::atan2(b, a);
}

bool areInCyclicOrder(double a, double b, double c) {
    return normalizeRad(b - a) < normalizeRad(c - a);
}

Vec3 setCoordinate(Vec3 source, double coordinate, Vec3 target, int axis) {
    const double t = (coordinate - source[axis]) / (target[axis] - source[axis]);
    return Vec3{{
        source[0] + (target[0] - source[0]) * t,
        source[1] + (target[1] - source[1]) * t,
        source[2] + (target[2] - source[2]) * t,
    }};
}

Vec3 nthVertex(double y, int n) {
    const double kR = kYFromLinRgb[0];
    const double kG = kYFromLinRgb[1];
    const double kB = kYFromLinRgb[2];
    const double coordA = (n % 4 > 1) ? 100.0 : 0.0;
    const double coordB = (n % 2 == 1) ? 100.0 : 0.0;
    if (n < 4) {
        const double r = (y - coordA * kG - coordB * kB) / kR;
        if (0.0 <= r && r <= 100.0) {
            return Vec3{{r, coordA, coordB}};
        }
        return Vec3{{-1.0, -1.0, -1.0}};
    }
    if (n < 8) {
        const double g = (y - coordB * kR - coordA * kB) / kG;
        if (0.0 <= g && g <= 100.0) {
            return Vec3{{coordB, g, coordA}};
        }
        return Vec3{{-1.0, -1.0, -1.0}};
    }
    const double b = (y - coordA * kR - coordB * kG) / kB;
    if (0.0 <= b && b <= 100.0) {
        return Vec3{{coordA, coordB, b}};
    }
    return Vec3{{-1.0, -1.0, -1.0}};
}

void bisectToSegment(double y, double targetHue, Vec3& leftOut, Vec3& rightOut) {
    Vec3 left{{-1.0, -1.0, -1.0}};
    Vec3 right{{-1.0, -1.0, -1.0}};
    double leftHue = 0.0;
    double rightHue = 0.0;
    bool initialized = false;
    bool uncut = true;
    for (int n = 0; n < 12; ++n) {
        const Vec3 mid = nthVertex(y, n);
        if (mid[0] < 0.0) {
            continue;
        }
        const double midHue = solverHueOf(mid);
        if (!initialized) {
            left = mid;
            right = mid;
            leftHue = midHue;
            rightHue = midHue;
            initialized = true;
            continue;
        }
        if (uncut || areInCyclicOrder(leftHue, midHue, rightHue)) {
            uncut = false;
            if (areInCyclicOrder(leftHue, targetHue, midHue)) {
                right = mid;
                rightHue = midHue;
            } else {
                left = mid;
                leftHue = midHue;
            }
        }
    }
    leftOut = left;
    rightOut = right;
}

Vec3 bisectToLimit(double y, double targetHue) {
    Vec3 left, right;
    bisectToSegment(y, targetHue, left, right);
    double leftHue = solverHueOf(left);
    for (int axis = 0; axis < 3; ++axis) {
        if (left[axis] != right[axis]) {
            int lPlane = 0;
            int rPlane = 0;
            if (left[axis] < right[axis]) {
                lPlane = static_cast<int>(std::floor(trueDelinearized(left[axis]) - 0.5));
                rPlane = static_cast<int>(std::ceil(trueDelinearized(right[axis]) - 0.5));
            } else {
                lPlane = static_cast<int>(std::ceil(trueDelinearized(left[axis]) - 0.5));
                rPlane = static_cast<int>(std::floor(trueDelinearized(right[axis]) - 0.5));
            }

            for (int iter = 0; iter < 8; ++iter) {
                if (std::abs(rPlane - lPlane) <= 1) {
                    break;
                }
                const int mPlane = static_cast<int>(std::floor(static_cast<double>(lPlane + rPlane) / 2.0));
                const int idx = std::clamp(mPlane, 0, 254);
                const double midPlaneCoord = kCriticalPlanes[idx];
                const Vec3 mid = setCoordinate(left, midPlaneCoord, right, axis);
                const double midHue = solverHueOf(mid);
                if (areInCyclicOrder(leftHue, targetHue, midHue)) {
                    right = mid;
                    rPlane = mPlane;
                } else {
                    left = mid;
                    leftHue = midHue;
                    lPlane = mPlane;
                }
            }
        }
    }
    return Vec3{{0.5 * (left[0] + right[0]), 0.5 * (left[1] + right[1]), 0.5 * (left[2] + right[2])}};
}

uint32_t argbFromLinRgb100(Vec3 linrgb) {
    return 0xFF000000u | (static_cast<uint32_t>(delinearized100(linrgb[0])) << 16) |
           (static_cast<uint32_t>(delinearized100(linrgb[1])) << 8) |
           static_cast<uint32_t>(delinearized100(linrgb[2]));
}

uint32_t findResultByJ(double hueRadians, double chroma, double y) {
    double j = std::sqrt(y) * 11.0;
    const auto& k = cam16Consts();
    const double tInnerCoeff = 1.0 / std::pow(1.64 - std::pow(0.29, k.n), 0.73);
    const double eHue = 0.25 * (std::cos(hueRadians + 2.0) + 3.8);
    const double p1 = eHue * (50000.0 / 13.0) * k.nc * k.ncb;
    const double hSin = std::sin(hueRadians);
    const double hCos = std::cos(hueRadians);

    for (int round = 0; round < 5; ++round) {
        const double jNorm = j / 100.0;
        const double alpha = (chroma == 0.0 || j == 0.0) ? 0.0 : (chroma / std::sqrt(jNorm));
        const double t = std::pow(alpha * tInnerCoeff, 1.0 / 0.9);
        const double ac = k.aw * std::pow(jNorm, 1.0 / k.c / k.z);
        const double p2 = ac / k.nbb;
        const double gamma = (23.0 * (p2 + 0.305) * t) / (23.0 * p1 + 11.0 * t * hCos + 108.0 * t * hSin);
        const double a = gamma * hCos;
        const double b = gamma * hSin;
        const double rA = (460.0 * p2 + 451.0 * a + 288.0 * b) / 1403.0;
        const double gA = (460.0 * p2 - 891.0 * a - 261.0 * b) / 1403.0;
        const double bA = (460.0 * p2 - 220.0 * a - 6300.0 * b) / 1403.0;

        const Vec3 vec{{
            solverInverseChromaticAdaptation(rA),
            solverInverseChromaticAdaptation(gA),
            solverInverseChromaticAdaptation(bA),
        }};
        const Vec3 linrgb = mul3x3(kLinrgbFromScaledDiscount, vec);
        if (linrgb[0] < 0.0 || linrgb[1] < 0.0 || linrgb[2] < 0.0) {
            return 0;
        }
        const double fnj = kYFromLinRgb[0] * linrgb[0] + kYFromLinRgb[1] * linrgb[1] + kYFromLinRgb[2] * linrgb[2];
        if (fnj <= 0.0) {
            return 0;
        }
        if (round == 4 || std::abs(fnj - y) < 0.002) {
            if (linrgb[0] > 100.01 || linrgb[1] > 100.01 || linrgb[2] > 100.01) {
                return 0;
            }
            return argbFromLinRgb100(linrgb);
        }
        j = j - (fnj - y) * j / (2.0 * fnj);
    }
    return 0;
}

uint32_t solveHctInGamut(double hue, double chroma, double tone) {
    if (chroma < 0.0001 || tone < 0.0001 || tone > 99.9999) {
        const uint8_t b = delinearized100(yFromLstar(tone));
        return 0xFF000000u | (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(b) << 8) | b;
    }
    const double hueDeg = normalizeDeg(hue);
    const double hueRad = hueDeg * (kPi / 180.0);
    const double y = yFromLstar(tone);
    if (const uint32_t exact = findResultByJ(hueRad, chroma, y); exact != 0) {
        return exact;
    }
    return argbFromLinRgb100(bisectToLimit(y, hueRad));
}

HctColor dislikeFix(HctColor c) {
    const int h = static_cast<int>(c.hue + 0.5);
    const int ch = static_cast<int>(c.chroma + 0.5);
    const int t = static_cast<int>(c.tone + 0.5);
    if (h >= 90 && h <= 111 && ch > 16 && t < 65) {
        return HctColor{c.hue, c.chroma, 70.0};
    }
    return c;
}

// ---------- Material Wu + KMeans (QuantizeCelebi) ----------

struct WuBox {
    int r0 = 0, r1 = 0, g0 = 0, g1 = 0, b0 = 0, b1 = 0;
    int vol = 0;
};

constexpr int kIndexBits = 5;
constexpr int kIndexCount = (1 << kIndexBits) + 1;  // 33
constexpr int kTotalBins = kIndexCount * kIndexCount * kIndexCount;

inline int wuIdx(int r, int g, int b) {
    return (r << 10) + (r << 6) + r + (g << 5) + g + b;
}

std::vector<uint32_t> quantizeWu(const std::unordered_map<uint32_t, int>& counts, int maxColors) {
    std::vector<int64_t> weights(kTotalBins, 0);
    std::vector<int64_t> momentsR(kTotalBins, 0);
    std::vector<int64_t> momentsG(kTotalBins, 0);
    std::vector<int64_t> momentsB(kTotalBins, 0);
    std::vector<double> moments(kTotalBins, 0.0);

    for (const auto& [argb, cnt] : counts) {
        const int r = static_cast<int>((argb >> 16) & 0xFF);
        const int g = static_cast<int>((argb >> 8) & 0xFF);
        const int b = static_cast<int>(argb & 0xFF);
        const int inr = (r >> 3) + 1;
        const int ing = (g >> 3) + 1;
        const int inb = (b >> 3) + 1;
        const int idx = wuIdx(inr, ing, inb);
        weights[idx] += cnt;
        momentsR[idx] += static_cast<int64_t>(r) * cnt;
        momentsG[idx] += static_cast<int64_t>(g) * cnt;
        momentsB[idx] += static_cast<int64_t>(b) * cnt;
        moments[idx] += static_cast<double>(cnt) * (r * r + g * g + b * b);
    }

    for (int r = 1; r < kIndexCount; ++r) {
        std::array<int64_t, kIndexCount> area{}, areaR{}, areaG{}, areaB{};
        std::array<double, kIndexCount> area2{};
        for (int g = 1; g < kIndexCount; ++g) {
            int64_t line = 0, lineR = 0, lineG = 0, lineB = 0;
            double line2 = 0.0;
            for (int b = 1; b < kIndexCount; ++b) {
                const int idx = wuIdx(r, g, b);
                line += weights[idx];
                lineR += momentsR[idx];
                lineG += momentsG[idx];
                lineB += momentsB[idx];
                line2 += moments[idx];

                area[b] += line;
                areaR[b] += lineR;
                areaG[b] += lineG;
                areaB[b] += lineB;
                area2[b] += line2;

                const int prev = wuIdx(r - 1, g, b);
                weights[idx] = weights[prev] + area[b];
                momentsR[idx] = momentsR[prev] + areaR[b];
                momentsG[idx] = momentsG[prev] + areaG[b];
                momentsB[idx] = momentsB[prev] + areaB[b];
                moments[idx] = moments[prev] + area2[b];
            }
        }
    }

    auto vol = [](const WuBox& c, const std::vector<int64_t>& m) -> int64_t {
        return (m[wuIdx(c.r1, c.g1, c.b1)] - m[wuIdx(c.r1, c.g1, c.b0)] - m[wuIdx(c.r1, c.g0, c.b1)] +
                m[wuIdx(c.r1, c.g0, c.b0)] - m[wuIdx(c.r0, c.g1, c.b1)] + m[wuIdx(c.r0, c.g1, c.b0)] +
                m[wuIdx(c.r0, c.g0, c.b1)] - m[wuIdx(c.r0, c.g0, c.b0)]);
    };
    auto bottom = [](const WuBox& c, int dir, const std::vector<int64_t>& m) -> int64_t {
        switch (dir) {
        case 0:
            return -m[wuIdx(c.r0, c.g1, c.b1)] + m[wuIdx(c.r0, c.g1, c.b0)] + m[wuIdx(c.r0, c.g0, c.b1)] -
                   m[wuIdx(c.r0, c.g0, c.b0)];
        case 1:
            return -m[wuIdx(c.r1, c.g0, c.b1)] + m[wuIdx(c.r1, c.g0, c.b0)] + m[wuIdx(c.r0, c.g0, c.b1)] -
                   m[wuIdx(c.r0, c.g0, c.b0)];
        default:
            return -m[wuIdx(c.r1, c.g1, c.b0)] + m[wuIdx(c.r1, c.g0, c.b0)] + m[wuIdx(c.r0, c.g1, c.b0)] -
                   m[wuIdx(c.r0, c.g0, c.b0)];
        }
    };
    auto top = [](const WuBox& c, int dir, int pos, const std::vector<int64_t>& m) -> int64_t {
        switch (dir) {
        case 0:
            return m[wuIdx(pos, c.g1, c.b1)] - m[wuIdx(pos, c.g1, c.b0)] - m[wuIdx(pos, c.g0, c.b1)] +
                   m[wuIdx(pos, c.g0, c.b0)];
        case 1:
            return m[wuIdx(c.r1, pos, c.b1)] - m[wuIdx(c.r1, pos, c.b0)] - m[wuIdx(c.r0, pos, c.b1)] +
                   m[wuIdx(c.r0, pos, c.b0)];
        default:
            return m[wuIdx(c.r1, c.g1, pos)] - m[wuIdx(c.r1, c.g0, pos)] - m[wuIdx(c.r0, c.g1, pos)] +
                   m[wuIdx(c.r0, c.g0, pos)];
        }
    };

    auto variance = [&](const WuBox& c) -> double {
        const double dr = static_cast<double>(vol(c, momentsR));
        const double dg = static_cast<double>(vol(c, momentsG));
        const double db = static_cast<double>(vol(c, momentsB));
        const double xx = moments[wuIdx(c.r1, c.g1, c.b1)] - moments[wuIdx(c.r1, c.g1, c.b0)] -
                          moments[wuIdx(c.r1, c.g0, c.b1)] + moments[wuIdx(c.r1, c.g0, c.b0)] -
                          moments[wuIdx(c.r0, c.g1, c.b1)] + moments[wuIdx(c.r0, c.g1, c.b0)] +
                          moments[wuIdx(c.r0, c.g0, c.b1)] - moments[wuIdx(c.r0, c.g0, c.b0)];
        const double hyp = dr * dr + dg * dg + db * db;
        const int64_t v = vol(c, weights);
        return v > 0 ? (xx - hyp / static_cast<double>(v)) : 0.0;
    };

    auto maximize = [&](const WuBox& c, int dir, int first, int last, int& cut, int64_t wholeR, int64_t wholeG,
                        int64_t wholeB, int64_t wholeW) -> double {
        const int64_t baseR = bottom(c, dir, momentsR);
        const int64_t baseG = bottom(c, dir, momentsG);
        const int64_t baseB = bottom(c, dir, momentsB);
        const int64_t baseW = bottom(c, dir, weights);
        double maxV = 0.0;
        cut = -1;
        for (int i = first; i < last; ++i) {
            const int64_t halfR = baseR + top(c, dir, i, momentsR);
            const int64_t halfG = baseG + top(c, dir, i, momentsG);
            const int64_t halfB = baseB + top(c, dir, i, momentsB);
            const int64_t halfW = baseW + top(c, dir, i, weights);
            if (halfW == 0) {
                continue;
            }
            const double temp1 =
                static_cast<double>(halfR * halfR + halfG * halfG + halfB * halfB) / static_cast<double>(halfW);
            const int64_t remR = wholeR - halfR;
            const int64_t remG = wholeG - halfG;
            const int64_t remB = wholeB - halfB;
            const int64_t remW = wholeW - halfW;
            if (remW == 0) {
                continue;
            }
            const double temp2 =
                static_cast<double>(remR * remR + remG * remG + remB * remB) / static_cast<double>(remW);
            if (temp1 + temp2 > maxV) {
                maxV = temp1 + temp2;
                cut = i;
            }
        }
        return maxV;
    };

    std::vector<WuBox> cubes(static_cast<size_t>(maxColors));
    cubes[0] = WuBox{0, kIndexCount - 1, 0, kIndexCount - 1, 0, kIndexCount - 1, 0};
    std::vector<double> vv(static_cast<size_t>(maxColors), 0.0);
    int next = 0;
    int actualColors = maxColors;
    for (int i = 1; i < maxColors; ++i) {
        WuBox& c1 = cubes[next];
        WuBox& c2 = cubes[i];
        const int64_t wholeR = vol(c1, momentsR);
        const int64_t wholeG = vol(c1, momentsG);
        const int64_t wholeB = vol(c1, momentsB);
        const int64_t wholeW = vol(c1, weights);
        int cutR = -1, cutG = -1, cutB = -1;
        const double maxR = maximize(c1, 0, c1.r0 + 1, c1.r1, cutR, wholeR, wholeG, wholeB, wholeW);
        const double maxG = maximize(c1, 1, c1.g0 + 1, c1.g1, cutG, wholeR, wholeG, wholeB, wholeW);
        const double maxB = maximize(c1, 2, c1.b0 + 1, c1.b1, cutB, wholeR, wholeG, wholeB, wholeW);

        int dir = -1;
        if (maxR >= maxG && maxR >= maxB && cutR >= 0) {
            dir = 0;
        } else if (maxG >= maxR && maxG >= maxB && cutG >= 0) {
            dir = 1;
        } else if (cutB >= 0) {
            dir = 2;
        }
        if (dir < 0) {
            actualColors = i;
            break;
        }

        c2 = c1;
        if (dir == 0) {
            c2.r0 = c1.r1 = cutR;
        } else if (dir == 1) {
            c2.g0 = c1.g1 = cutG;
        } else {
            c2.b0 = c1.b1 = cutB;
        }
        c1.vol = (c1.r1 - c1.r0) * (c1.g1 - c1.g0) * (c1.b1 - c1.b0);
        c2.vol = (c2.r1 - c2.r0) * (c2.g1 - c2.g0) * (c2.b1 - c2.b0);

        vv[next] = (c1.vol > 1) ? variance(c1) : 0.0;
        vv[i] = (c2.vol > 1) ? variance(c2) : 0.0;

        next = 0;
        double temp = vv[0];
        for (int k = 1; k <= i; ++k) {
            if (vv[k] > temp) {
                temp = vv[k];
                next = k;
            }
        }
        if (temp <= 0.0) {
            actualColors = i + 1;
            break;
        }
    }

    std::vector<uint32_t> centroids;
    centroids.reserve(static_cast<size_t>(actualColors));
    for (int k = 0; k < actualColors; ++k) {
        const int64_t w = vol(cubes[k], weights);
        if (w <= 0) {
            continue;
        }
        const uint32_t r = static_cast<uint32_t>(vol(cubes[k], momentsR) / w);
        const uint32_t g = static_cast<uint32_t>(vol(cubes[k], momentsG) / w);
        const uint32_t b = static_cast<uint32_t>(vol(cubes[k], momentsB) / w);
        centroids.push_back(0xFF000000u | ((r & 0xFFu) << 16) | ((g & 0xFFu) << 8) | (b & 0xFFu));
    }
    return centroids;
}

struct JavaRandom {
    uint64_t seed = 0;
    static constexpr uint64_t kMask = (1ULL << 48) - 1ULL;

    explicit JavaRandom(uint64_t s) : seed((s ^ 0x5DEECE66DULL) & kMask) {}

    int32_t next(unsigned int bits) {
        seed = (seed * 0x5DEECE66DULL + 0xBULL) & kMask;
        return static_cast<int32_t>(seed >> (48U - bits));
    }

    int32_t nextInt(int32_t bound) {
        const int32_t m = bound - 1;
        if ((bound & m) == 0) {
            return static_cast<int32_t>((static_cast<int64_t>(bound) * static_cast<int64_t>(next(31))) >> 31);
        }
        while (true) {
            const int32_t u = next(31);
            const int32_t x = u % bound;
            if (u - x + m >= 0) {
                return x;
            }
        }
    }
};

std::unordered_map<uint32_t, int> quantizeCelebi(const std::vector<uint32_t>& pixels, int maxColors) {
    std::unordered_map<uint32_t, int> rawCounts;
    std::vector<uint32_t> orderedUnique;
    rawCounts.reserve(pixels.size() / 4 + 16);
    orderedUnique.reserve(pixels.size() / 4 + 16);
    for (uint32_t p : pixels) {
        auto [it, inserted] = rawCounts.emplace(p, 0);
        if (inserted) {
            orderedUnique.push_back(p);
        }
        it->second++;
    }

    const std::vector<uint32_t> wuCentroids = quantizeWu(rawCounts, maxColors);
    const size_t pointCount = orderedUnique.size();
    size_t clusterCount = std::min<size_t>(static_cast<size_t>(std::max(0, maxColors)), pointCount);
    if (!wuCentroids.empty()) {
        clusterCount = std::min(clusterCount, wuCentroids.size());
    }
    if (clusterCount == 0) {
        return {};
    }

    std::vector<LabColor> points(pointCount);
    std::vector<int> counts(pointCount);
    for (size_t i = 0; i < pointCount; ++i) {
        points[i] = argbToLab(orderedUnique[i]);
        counts[i] = rawCounts[orderedUnique[i]];
    }

    std::vector<LabColor> clusters(clusterCount);
    for (size_t i = 0; i < clusterCount; ++i) {
        clusters[i] = argbToLab(wuCentroids[i]);
    }

    JavaRandom rng(0x42688);
    std::vector<int> clusterIndices(pointCount);
    for (size_t i = 0; i < pointCount; ++i) {
        clusterIndices[i] = rng.nextInt(static_cast<int32_t>(clusterCount));
    }

    struct DistIdx {
        double dist = -1.0;
        int idx = -1;
    };
    std::vector<std::vector<DistIdx>> distMatrix(clusterCount, std::vector<DistIdx>(clusterCount));
    std::vector<int> pixelCountSums(clusterCount, 0);

    auto distSq = [](const LabColor& a, const LabColor& b) {
        const double dl = a.L - b.L;
        const double da = a.a - b.a;
        const double db = a.b - b.b;
        return dl * dl + da * da + db * db;
    };

    constexpr int kMaxIterations = 10;
    constexpr double kMinMovementDistance = 3.0;
    for (int iteration = 0; iteration < kMaxIterations; ++iteration) {
        for (size_t i = 0; i < clusterCount; ++i) {
            for (size_t j = i + 1; j < clusterCount; ++j) {
                const double d = distSq(clusters[i], clusters[j]);
                distMatrix[j][i] = {d, static_cast<int>(i)};
                distMatrix[i][j] = {d, static_cast<int>(j)};
            }
            std::stable_sort(distMatrix[i].begin(), distMatrix[i].end(),
                             [](const DistIdx& a, const DistIdx& b) { return a.dist < b.dist; });
        }

        int pointsMoved = 0;
        for (size_t i = 0; i < pointCount; ++i) {
            const int prevIdx = clusterIndices[i];
            const double prevDist = distSq(points[i], clusters[prevIdx]);
            double minDist = prevDist;
            int newIdx = -1;
            for (size_t j = 0; j < clusterCount; ++j) {
                if (distMatrix[prevIdx][j].dist >= 4.0 * prevDist) {
                    continue;
                }
                const double d = distSq(points[i], clusters[j]);
                if (d < minDist) {
                    minDist = d;
                    newIdx = static_cast<int>(j);
                }
            }
            if (newIdx == -1) {
                continue;
            }
            if (std::abs(std::sqrt(minDist) - std::sqrt(prevDist)) > kMinMovementDistance) {
                ++pointsMoved;
                clusterIndices[i] = newIdx;
            }
        }

        if (pointsMoved == 0 && iteration != 0) {
            break;
        }

        std::vector<double> sumL(clusterCount, 0.0), sumA(clusterCount, 0.0), sumB(clusterCount, 0.0);
        std::fill(pixelCountSums.begin(), pixelCountSums.end(), 0);
        for (size_t i = 0; i < pointCount; ++i) {
            const int ci = clusterIndices[i];
            const int cnt = counts[i];
            pixelCountSums[ci] += cnt;
            sumL[ci] += points[i].L * static_cast<double>(cnt);
            sumA[ci] += points[i].a * static_cast<double>(cnt);
            sumB[ci] += points[i].b * static_cast<double>(cnt);
        }
        for (size_t c = 0; c < clusterCount; ++c) {
            if (pixelCountSums[c] == 0) {
                clusters[c] = LabColor{0.0, 0.0, 0.0};
            } else {
                const double denom = static_cast<double>(pixelCountSums[c]);
                clusters[c] = LabColor{sumL[c] / denom, sumA[c] / denom, sumB[c] / denom};
            }
        }
    }

    std::unordered_map<uint32_t, int> pop;
    for (size_t c = 0; c < clusterCount; ++c) {
        if (pixelCountSums[c] == 0) {
            continue;
        }
        const uint32_t argb = labToArgb(clusters[c].L, clusters[c].a, clusters[c].b);
        pop.emplace(argb, pixelCountSums[c]);
    }
    return pop;
}

// ---------- Dank16 Palette Helpers ----------

struct RgbNorm {
    double r, g, b;
};

struct HslNorm {
    double h, s, l;
};

struct HsvNorm {
    double h, s, v;
};

RgbNorm hexToRgbNorm(std::string_view hex) {
    if (!hex.empty() && hex.front() == '#') {
        hex.remove_prefix(1);
    }
    unsigned int r = 0, g = 0, b = 0;
    if (hex.size() >= 6) {
        std::sscanf(hex.data(), "%02x%02x%02x", &r, &g, &b);
    }
    return {r / 255.0, g / 255.0, b / 255.0};
}

std::string rgbNormToHex(RgbNorm rgb) {
    const int r = static_cast<int>(std::clamp(rgb.r, 0.0, 1.0) * 255.0);
    const int g = static_cast<int>(std::clamp(rgb.g, 0.0, 1.0) * 255.0);
    const int b = static_cast<int>(std::clamp(rgb.b, 0.0, 1.0) * 255.0);
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", r, g, b);
    return std::string(buf);
}

HslNorm rgbNormToHsl(RgbNorm rgb) {
    const double mx = std::max({rgb.r, rgb.g, rgb.b});
    const double mn = std::min({rgb.r, rgb.g, rgb.b});
    const double l = 0.5 * (mx + mn);
    const double d = mx - mn;
    if (d == 0.0) {
        return {0.0, 0.0, l};
    }
    const double s = l > 0.5 ? d / (2.0 - mx - mn) : d / (mx + mn);
    double h = 0.0;
    if (mx == rgb.r) {
        h = (rgb.g - rgb.b) / d + (rgb.g < rgb.b ? 6.0 : 0.0);
    } else if (mx == rgb.g) {
        h = (rgb.b - rgb.r) / d + 2.0;
    } else {
        h = (rgb.r - rgb.g) / d + 4.0;
    }
    return {h / 6.0, s, l};
}

HsvNorm rgbNormToHsv(RgbNorm rgb) {
    const double mx = std::max({rgb.r, rgb.g, rgb.b});
    const double mn = std::min({rgb.r, rgb.g, rgb.b});
    const double d = mx - mn;
    double h = 0.0;
    if (d != 0.0) {
        if (mx == rgb.r) {
            h = std::fmod((rgb.g - rgb.b) / d, 6.0) / 6.0;
        } else if (mx == rgb.g) {
            h = ((rgb.b - rgb.r) / d + 2.0) / 6.0;
        } else {
            h = ((rgb.r - rgb.g) / d + 4.0) / 6.0;
        }
        if (h < 0.0) {
            h += 1.0;
        }
    }
    return {h, mx == 0.0 ? 0.0 : d / mx, mx};
}

RgbNorm hsvNormToRgb(HsvNorm hsv) {
    const double c = hsv.v * hsv.s;
    const double sector = hsv.h * 6.0;
    const double x = c * (1.0 - std::abs(std::fmod(sector, 2.0) - 1.0));
    const double m = hsv.v - c;
    double r = 0, g = 0, b = 0;
    const int s = static_cast<int>(sector) % 6;
    if (s == 0) {
        r = c;
        g = x;
    } else if (s == 1) {
        r = x;
        g = c;
    } else if (s == 2) {
        g = c;
        b = x;
    } else if (s == 3) {
        g = x;
        b = c;
    } else if (s == 4) {
        r = x;
        b = c;
    } else {
        r = c;
        b = x;
    }
    return {r + m, g + m, b + m};
}

double blendHueUnit(double base, double target, double factor) {
    double diff = target - base;
    if (diff > 0.5) {
        diff -= 1.0;
    } else if (diff < -0.5) {
        diff += 1.0;
    }
    double r = base + diff * factor;
    if (r < 0.0) {
        r += 1.0;
    } else if (r >= 1.0) {
        r -= 1.0;
    }
    return r;
}

double deltaPhiStarContrast(std::string_view fgHex, std::string_view bgHex, bool isLightMode) {
    const uint32_t fg = parseHexArgb(fgHex).value_or(0xFF000000u);
    const uint32_t bg = parseHexArgb(bgHex).value_or(0xFF000000u);
    const double lf = argbToLab(fg).L;
    const double lb = argbToLab(bg).L;
    constexpr double kPhi = 1.618;
    constexpr double kInv = 0.618;
    double lc = std::pow(std::abs(std::pow(lb, kPhi) - std::pow(lf, kPhi)), kInv) * 1.414 - 40.0;
    if (!isLightMode) {
        lc += 5.0;
    }
    return lc;
}

std::string ensureContrastDpsLstar(std::string_view hexColor, std::string_view hexBg, double minLc, bool isLightMode) {
    if (deltaPhiStarContrast(hexColor, hexBg, isLightMode) >= minLc) {
        return std::string(hexColor);
    }
    const uint32_t fg = parseHexArgb(hexColor).value_or(0xFF888888u);
    LabColor lab = argbToLab(fg);
    const double dir = isLightMode ? -1.0 : 1.0;
    for (int i = 0; i < 120; ++i) {
        lab.L = std::clamp(lab.L + dir * 0.5, 0.0, 100.0);
        const std::string cand = argbToHex(labToArgb(lab.L, lab.a, lab.b));
        if (deltaPhiStarContrast(cand, hexBg, isLightMode) >= minLc) {
            return cand;
        }
    }
    return std::string(hexColor);
}

std::string ensureContrastDpsBidi(std::string_view hexColor, std::string_view hexBg, double minLc, bool isLightMode) {
    if (deltaPhiStarContrast(hexColor, hexBg, isLightMode) >= minLc) {
        return std::string(hexColor);
    }
    const uint32_t fg = parseHexArgb(hexColor).value_or(0xFF888888u);
    const LabColor orig = argbToLab(fg);
    std::string darkerRes, lighterRes;
    double darkerL = orig.L, lighterL = orig.L;
    bool darkerOk = false, lighterOk = false;

    for (int i = 0; i < 120; ++i) {
        if (!darkerOk) {
            darkerL = std::max(0.0, orig.L - i * 0.5);
            const std::string cand = argbToHex(labToArgb(darkerL, orig.a, orig.b));
            if (deltaPhiStarContrast(cand, hexBg, isLightMode) >= minLc) {
                darkerRes = cand;
                darkerOk = true;
            }
        }
        if (!lighterOk) {
            lighterL = std::min(100.0, orig.L + i * 0.5);
            const std::string cand = argbToHex(labToArgb(lighterL, orig.a, orig.b));
            if (deltaPhiStarContrast(cand, hexBg, isLightMode) >= minLc) {
                lighterRes = cand;
                lighterOk = true;
            }
        }
        if (darkerOk && lighterOk) {
            break;
        }
    }
    if (darkerOk && lighterOk) {
        return (std::abs(darkerL - orig.L) <= std::abs(lighterL - orig.L)) ? darkerRes : lighterRes;
    }
    if (darkerOk) return darkerRes;
    if (lighterOk) return lighterRes;
    return std::string(hexColor);
}

std::string deriveDim(std::string_view bgHex, double hue, double sat, bool isLight) {
    const double bgL = argbToLab(parseHexArgb(bgHex).value_or(0xFF1A1A1Au)).L;
    const double targetL = std::clamp(bgL + (isLight ? -22.0 : 22.0), 0.0, 100.0);
    const RgbNorm tint = hsvNormToRgb({hue, sat, 0.5});
    const uint32_t tintArgb = 0xFF000000u | (static_cast<uint32_t>(std::lround(tint.r * 255.0)) << 16) |
                              (static_cast<uint32_t>(std::lround(tint.g * 255.0)) << 8) |
                              static_cast<uint32_t>(std::lround(tint.b * 255.0));
    const LabColor tintLab = argbToLab(tintArgb);
    return argbToHex(labToArgb(targetL, tintLab.a, tintLab.b));
}

std::string deriveContainer(std::string_view primary, bool isLight) {
    const HsvNorm hsv = rgbNormToHsv(hexToRgbNorm(primary));
    if (isLight) {
        return rgbNormToHex(hsvNormToRgb({hsv.h, hsv.s * 0.32, std::min(hsv.v * 1.77, 1.0)}));
    }
    return rgbNormToHex(hsvNormToRgb({hsv.h, std::min(hsv.s * 1.834, 1.0), hsv.v * 0.463}));
}

std::string lightestReadableTone(std::string_view primary, std::string_view bg, double target, bool isLight) {
    const auto argb = parseHexArgb(primary);
    if (!argb.has_value()) {
        return ensureContrastDpsLstar(primary, bg, target, isLight);
    }
    const HctColor p = argbToHct(*argb);
    for (double tone = 100.0; tone >= 0.0; tone -= 0.5) {
        const std::string cand = argbToHex(hctToArgb(p.hue, p.chroma, tone));
        if (deltaPhiStarContrast(cand, bg, isLight) >= target) {
            return cand;
        }
    }
    return std::string(primary);
}

std::string rotateTowardPrimary(std::string_view hex, HctColor primary, double strength) {
    const auto argb = parseHexArgb(hex);
    if (!argb.has_value()) {
        return std::string(hex);
    }
    const HctColor c = argbToHct(*argb);
    const double rot = std::min(diffDeg(c.hue, primary.hue) * 0.8, 100.0) * strength;
    const double hue = normalizeDeg(c.hue + rot * rotDir(c.hue, primary.hue));
    return argbToHex(hctToArgb(hue, c.chroma, c.tone));
}

std::array<std::string, 16> generateDank16Side(
    std::string_view primaryColor,
    std::string_view bgOverride,
    std::string_view containerOverride,
    bool isLight,
    std::string_view profile) {
    const std::string primary = normalizeHexColor(primaryColor).value_or("#7aa2f7");
    const std::string baseColor =
        containerOverride.empty() ? deriveContainer(primary, isLight) : std::string(containerOverride);
    const std::string bgColor = bgOverride.empty() ? (isLight ? "#f8f8f8" : "#1a1a1a") : std::string(bgOverride);

    const HsvNorm hsv = rgbNormToHsv(hexToRgbNorm(baseColor));
    const HsvNorm ph = rgbNormToHsv(hexToRgbNorm(primary));

    const double normalTarget = isLight ? 70.0 : 40.0;
    const double accentTarget = isLight ? 58.0 : 24.5;

    const double baseSat = std::max(ph.s, 0.5);
    const double baseVal = std::max(ph.v, 0.5);
    const double redH = blendHueUnit(0.0, ph.h, 0.12);
    const double greenH = blendHueUnit(0.33, ph.h, 0.10);
    const double yellowH = blendHueUnit(0.14, ph.h, 0.04);

    std::array<std::string, 16> p;
    p[0] = bgColor;
    if (isLight) {
        p[1] = ensureContrastDpsLstar(rgbNormToHex(hsvNormToRgb({redH, std::min(baseSat * 1.2, 1.0), baseVal * 0.95})),
                                      bgColor, normalTarget, true);
        p[2] = ensureContrastDpsLstar(rgbNormToHex(hsvNormToRgb({greenH, std::min(baseSat * 1.3, 1.0), baseVal * 0.75})),
                                      bgColor, normalTarget, true);
        p[3] = ensureContrastDpsLstar(
            rgbNormToHex(hsvNormToRgb({yellowH, std::min(baseSat * 1.5, 1.0), std::min(baseVal * 1.2, 1.0)})), bgColor,
            normalTarget, true);
        p[4] = ensureContrastDpsLstar(
            rgbNormToHex(hsvNormToRgb({ph.h, std::min(ph.s * 1.05, 1.0), std::min(ph.v * 1.05, 1.0)})), bgColor,
            normalTarget, true);
        p[5] = lightestReadableTone(primary, bgColor, normalTarget, true);
        p[6] = primary;
        p[7] = ensureContrastDpsLstar(rgbNormToHex(hsvNormToRgb({hsv.h, baseSat * 0.08, baseVal * 0.28})), bgColor,
                                      normalTarget, true);
        p[8] = deriveDim(bgColor, hsv.h, baseSat * 0.05, true);
        p[9] = ensureContrastDpsBidi(
            rgbNormToHex(hsvNormToRgb({redH, std::min(baseSat * 1.0, 1.0), std::min(baseVal * 1.2, 1.0)})), bgColor,
            accentTarget, true);
        p[10] = ensureContrastDpsBidi(
            rgbNormToHex(hsvNormToRgb({greenH, std::min(baseSat * 1.1, 1.0), std::min(baseVal * 1.1, 1.0)})), bgColor,
            accentTarget, true);
        p[11] = ensureContrastDpsBidi(
            rgbNormToHex(hsvNormToRgb({yellowH, std::min(baseSat * 1.4, 1.0), std::min(baseVal * 1.3, 1.0)})), bgColor,
            accentTarget, true);
        p[12] = ensureContrastDpsBidi(
            rgbNormToHex(hsvNormToRgb({ph.h, std::min(ph.s * 1.1, 1.0), std::min(ph.v * 1.15, 1.0)})), bgColor,
            accentTarget, true);
        p[13] = ensureContrastDpsBidi(rgbNormToHex(hsvNormToRgb({ph.h, ph.s * 0.7, std::min(ph.v * 1.3, 1.0)})),
                                      bgColor, accentTarget, true);
        p[14] = rgbNormToHex(hsvNormToRgb({ph.h, ph.s * 0.5, std::min(ph.v * 1.3, 1.0)}));
        p[15] = rgbNormToHex(hsvNormToRgb({hsv.h, baseSat * 0.04, std::min(baseVal * 1.5, 1.0)}));
    } else {
        p[1] = ensureContrastDpsLstar(
            rgbNormToHex(hsvNormToRgb({redH, std::min(baseSat * 1.1, 1.0), std::min(baseVal * 1.15, 1.0)})), bgColor,
            normalTarget, false);
        p[2] = ensureContrastDpsLstar(
            rgbNormToHex(hsvNormToRgb({greenH, std::min(baseSat * 1.0, 1.0), std::min(baseVal * 1.0, 1.0)})), bgColor,
            normalTarget, false);
        p[3] = ensureContrastDpsLstar(
            rgbNormToHex(hsvNormToRgb({yellowH, std::min(baseSat * 1.1, 1.0), std::min(baseVal * 1.25, 1.0)})), bgColor,
            normalTarget, false);
        p[4] = ensureContrastDpsLstar(
            rgbNormToHex(hsvNormToRgb({ph.h, std::min(ph.s * 1.2, 1.0), ph.v * 0.95})), bgColor, normalTarget, false);
        p[5] = baseColor;
        p[6] = primary;
        p[7] = ensureContrastDpsLstar(
            rgbNormToHex(hsvNormToRgb({hsv.h, baseSat * 0.12, std::min(baseVal * 1.05, 1.0)})), bgColor, normalTarget,
            false);
        p[8] = deriveDim(bgColor, hsv.h, baseSat * 0.15, false);
        p[9] = ensureContrastDpsBidi(
            rgbNormToHex(hsvNormToRgb({redH, std::min(baseSat * 0.75, 1.0), std::min(baseVal * 1.35, 1.0)})), bgColor,
            accentTarget, false);
        p[10] = ensureContrastDpsBidi(
            rgbNormToHex(hsvNormToRgb({greenH, std::min(baseSat * 0.7, 1.0), std::min(baseVal * 1.2, 1.0)})), bgColor,
            accentTarget, false);
        p[11] = ensureContrastDpsBidi(
            rgbNormToHex(hsvNormToRgb({yellowH, std::min(baseSat * 0.7, 1.0), std::min(baseVal * 1.5, 1.0)})), bgColor,
            accentTarget, false);
        p[12] = ensureContrastDpsBidi(
            rgbNormToHex(hsvNormToRgb({ph.h, ph.s * 0.85, std::min(ph.v * 1.1, 1.0)})), bgColor, accentTarget, false);
        p[13] = rgbNormToHex(hsvNormToRgb({ph.h, ph.s * 0.7, std::min(ph.v * 1.3, 1.0)}));
        p[14] = rgbNormToHex(hsvNormToRgb({ph.h, ph.s * 0.45, std::min(ph.v * 1.4, 1.0)}));
        p[15] = ensureContrastDpsLstar(
            rgbNormToHex(hsvNormToRgb({hsv.h, baseSat * 0.05, std::min(baseVal * 1.45, 1.0)})), bgColor, normalTarget,
            false);
    }

    double strength = 0.0;
    if (profile == "low") strength = 0.25;
    else if (profile == "medium") strength = 0.5;
    else if (profile == "high") strength = 0.85;

    if (strength > 0.0) {
        const HctColor pHct = argbToHct(parseHexArgb(primary).value_or(0xFF7AA2F7u));
        if (pHct.chroma >= 5.0) {
            for (int i : {1, 2, 3, 4}) {
                p[i] = ensureContrastDpsLstar(rotateTowardPrimary(p[i], pHct, strength), bgColor, normalTarget, isLight);
            }
            for (int i : {9, 10, 11, 12}) {
                p[i] = ensureContrastDpsBidi(rotateTowardPrimary(p[i], pHct, strength), bgColor, accentTarget, isLight);
            }
            p[13] = rotateTowardPrimary(p[13], pHct, strength);
            if (isLight) {
                p[13] = ensureContrastDpsBidi(p[13], bgColor, accentTarget, true);
            }
            p[14] = rotateTowardPrimary(p[14], pHct, strength);
        }
    }
    return p;
}

void appendColorInfoObj(ipc::JsonMutDoc& doc, yyjson_mut_val* parent, const char* key, std::string_view hex) {
    yyjson_mut_val* obj = doc.newObj();
    const std::string hnorm = normalizeHexColor(hex).value_or("#000000");
    const std::string stripped = hnorm.substr(1);
    const RgbNorm rgb = hexToRgbNorm(hnorm);
    const HslNorm hsl = rgbNormToHsl(rgb);

    const std::string rStr = std::to_string(std::lround(rgb.r * 255.0));
    const std::string gStr = std::to_string(std::lround(rgb.g * 255.0));
    const std::string bStr = std::to_string(std::lround(rgb.b * 255.0));
    char hBuf[24], sBuf[24], lBuf[24];
    std::snprintf(hBuf, sizeof(hBuf), "%.1f", std::round(hsl.h * 3600.0) / 10.0);
    std::snprintf(sBuf, sizeof(sBuf), "%.1f%%", std::round(hsl.s * 1000.0) / 10.0);
    std::snprintf(lBuf, sizeof(lBuf), "%.1f%%", std::round(hsl.l * 1000.0) / 10.0);

    doc.addStr(obj, "hex", hnorm);
    doc.addStr(obj, "hex_stripped", stripped);
    doc.addStr(obj, "hex_alpha", hnorm + "ff");
    doc.addStr(obj, "hex_alpha_stripped", stripped + "ff");
    doc.addStr(obj, "alpha_hex", "#ff" + stripped);
    doc.addStr(obj, "alpha_hex_stripped", "ff" + stripped);
    doc.addStr(obj, "rgb", "rgb(" + rStr + ", " + gStr + ", " + bStr + ")");
    doc.addStr(obj, "rgba", "rgba(" + rStr + ", " + gStr + ", " + bStr + ", 1.0)");
    doc.addStr(obj, "hsl", std::string("hsl(") + hBuf + ", " + sBuf + ", " + lBuf + ")");
    doc.addStr(obj, "hsla", std::string("hsla(") + hBuf + ", " + sBuf + ", " + lBuf + ", 1.0)");
    doc.addStr(obj, "red", rStr);
    doc.addStr(obj, "green", gStr);
    doc.addStr(obj, "blue", bStr);
    doc.addStaticStr(obj, "alpha", "1.0");
    doc.addStr(obj, "hue", hBuf);
    doc.addStr(obj, "saturation", sBuf);
    doc.addStr(obj, "lightness", lBuf);
    yyjson_mut_obj_add(parent, yyjson_mut_str(doc.raw(), key), obj);
}

}  // namespace

double normalizeDegrees(double deg) {
    return normalizeDeg(deg);
}

int normalizeDegreesInt(int deg) {
    return normalizeDegInt(deg);
}

double lerpDouble(double start, double stop, double amount) {
    return (1.0 - amount) * start + amount * stop;
}

double yFromLstar(double lstar) {
    return 100.0 * labInvF((lstar + 16.0) / 116.0);
}

double lstarFromY(double y) {
    return 116.0 * labF(y / 100.0) - 16.0;
}

bool isYellowHue(double hue) {
    return hue >= 105.0 && hue < 125.0;
}

bool isBlueHue(double hue) {
    return hue >= 250.0 && hue < 270.0;
}

bool isCyanHue(double hue) {
    return hue >= 170.0 && hue < 207.0;
}

HctColor fixIfDisliked(const HctColor& c) {
    return dislikeFix(c);
}

namespace {
double ratioOfYs(double y1, double y2) {
    const double lighter = std::max(y1, y2);
    const double darker = std::min(y1, y2);
    return (lighter + 5.0) / (darker + 5.0);
}
}  // namespace

double ratioOfTones(double toneA, double toneB) {
    return ratioOfYs(yFromLstar(std::clamp(toneA, 0.0, 100.0)), yFromLstar(std::clamp(toneB, 0.0, 100.0)));
}

double lighterTone(double tone, double ratio) {
    if (tone < 0.0 || tone > 100.0) {
        return -1.0;
    }
    const double darkY = yFromLstar(tone);
    const double lightY = ratio * (darkY + 5.0) - 5.0;
    const double realContrast = ratioOfYs(lightY, darkY);
    const double delta = std::abs(realContrast - ratio);
    if (realContrast < ratio && delta > 0.04) {
        return -1.0;
    }
    const double rv = lstarFromY(lightY) + 0.4;
    return (rv < 0.0 || rv > 100.0) ? -1.0 : rv;
}

double darkerTone(double tone, double ratio) {
    if (tone < 0.0 || tone > 100.0) {
        return -1.0;
    }
    const double lightY = yFromLstar(tone);
    const double darkY = ((lightY + 5.0) / ratio) - 5.0;
    const double realContrast = ratioOfYs(lightY, darkY);
    const double delta = std::abs(realContrast - ratio);
    if (realContrast < ratio && delta > 0.04) {
        return -1.0;
    }
    const double rv = lstarFromY(darkY) - 0.4;
    return (rv < 0.0 || rv > 100.0) ? -1.0 : rv;
}

double lighterToneUnsafe(double tone, double ratio) {
    const double res = lighterTone(tone, ratio);
    return res < 0.0 ? 100.0 : res;
}

double darkerToneUnsafe(double tone, double ratio) {
    const double res = darkerTone(tone, ratio);
    return res < 0.0 ? 0.0 : res;
}

std::optional<std::string> normalizeHexColor(std::string_view value, std::string* errOut) {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) value.remove_prefix(1);
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.remove_suffix(1);
    if (!value.empty() && value.front() == '#') {
        value.remove_prefix(1);
    }
    if (value.size() != 6) {
        if (errOut) *errOut = "invalid hex color";
        return std::nullopt;
    }
    std::string out = "#";
    out.reserve(7);
    for (char c : value) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) {
            if (errOut) *errOut = "invalid hex color";
            return std::nullopt;
        }
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::optional<uint32_t> parseHexArgb(std::string_view hex) {
    auto norm = normalizeHexColor(hex);
    if (!norm.has_value()) {
        return std::nullopt;
    }
    unsigned int rgb = 0;
    std::sscanf(norm->c_str() + 1, "%06x", &rgb);
    return 0xFF000000u | rgb;
}

std::string argbToHex(uint32_t argb) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%06x", argb & 0xFFFFFFu);
    return std::string(buf);
}

HctColor argbToHct(uint32_t argb) {
    double x, y, z;
    argbToXyz(argb, x, y, z);
    return cam16HctFromXyz(x, y, z);
}

uint32_t hctToArgb(double hue, double chroma, double tone) {
    return solveHctInGamut(normalizeDeg(hue), std::max(0.0, chroma), std::clamp(tone, 0.0, 100.0));
}

std::optional<std::string> extractSourceColor(const std::string& imagePath, std::string* errOut) {
    QImageReader reader(QString::fromStdString(imagePath));
    reader.setAutoTransform(true);
    const QSize sz = reader.size();
    constexpr int kMaxDim = 512;
    if (sz.isValid() && (sz.width() > kMaxDim || sz.height() > kMaxDim)) {
        reader.setScaledSize(sz.scaled(kMaxDim, kMaxDim, Qt::KeepAspectRatio));
    }
    QImage img = reader.read();
    if (img.isNull()) {
        if (errOut) *errOut = reader.errorString().toStdString();
        return std::nullopt;
    }
    if (img.width() > kMaxDim || img.height() > kMaxDim) {
        img = img.scaled(kMaxDim, kMaxDim, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    if (img.format() != QImage::Format_ARGB32) {
        img = img.convertToFormat(QImage::Format_ARGB32);
    }

    std::vector<uint32_t> pixels;
    pixels.reserve(static_cast<size_t>(img.width()) * static_cast<size_t>(img.height()));
    for (int y = 0; y < img.height(); ++y) {
        const auto* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            const QRgb p = line[x];
            if (qAlpha(p) == 255) {
                pixels.push_back(static_cast<uint32_t>(p));
            }
        }
    }
    if (pixels.empty()) {
        if (errOut) *errOut = "no opaque pixels in image";
        return std::nullopt;
    }

    const auto population = quantizeCelebi(pixels, 128);
    if (population.empty()) {
        if (errOut) *errOut = "no usable color in image";
        return std::nullopt;
    }

    std::vector<uint32_t> keys;
    keys.reserve(population.size());
    for (const auto& [k, _] : population) {
        keys.push_back(k);
    }
    std::sort(keys.begin(), keys.end());

    std::array<int, 360> huePopulation{};
    int total = 0;
    std::vector<HctColor> hcts;
    hcts.reserve(keys.size());
    for (uint32_t argb : keys) {
        const HctColor hct = argbToHct(argb);
        hcts.push_back(hct);
        const int cnt = population.at(argb);
        huePopulation[normalizeDegInt(static_cast<int>(hct.hue))] += cnt;
        total += cnt;
    }
    if (total == 0) {
        if (errOut) *errOut = "zero pixel population";
        return std::nullopt;
    }

    std::array<double, 360> excited{};
    for (int hue = 0; hue < 360; ++hue) {
        const double prop = static_cast<double>(huePopulation[hue]) / static_cast<double>(total);
        for (int i = hue - 14; i < hue + 16; ++i) {
            excited[normalizeDegInt(i)] += prop;
        }
    }

    constexpr double kTargetChroma = 48.0;
    constexpr double kWeightProp = 0.7;
    constexpr double kWeightAbove = 0.3;
    constexpr double kWeightBelow = 0.1;

    struct Scored {
        HctColor hct;
        double score = 0.0;
    };
    std::vector<Scored> scored;
    scored.reserve(hcts.size());
    for (const HctColor& hct : hcts) {
        const double prop = excited[normalizeDegInt(static_cast<int>(std::lround(hct.hue)))];
        const double w = (hct.chroma < kTargetChroma) ? kWeightBelow : kWeightAbove;
        const double s = prop * 100.0 * kWeightProp + (hct.chroma - kTargetChroma) * w;
        scored.push_back({hct, s});
    }
    std::stable_sort(scored.begin(), scored.end(), [](const Scored& a, const Scored& b) { return a.score > b.score; });

    for (double cutoff = 20.0; cutoff >= 0.0; cutoff -= 1.0) {
        for (const auto& s : scored) {
            if (s.hct.chroma > cutoff && s.hct.tone > cutoff * 3.0) {
                const HctColor fixed = dislikeFix(s.hct);
                return argbToHex(hctToArgb(fixed.hue, fixed.chroma, fixed.tone));
            }
        }
    }

    if (errOut) *errOut = "no color cleared scoring cutoff";
    return std::nullopt;
}

std::optional<std::string> stageSvgToTempPng(const std::string& svgPath, std::string* errOut) {
    QImageReader reader(QString::fromStdString(svgPath));
    QSize sz = reader.size();
    constexpr int kMaxDim = 512;
    if (sz.isValid() && sz.width() > 0 && sz.height() > 0) {
        reader.setScaledSize(sz.scaled(kMaxDim, kMaxDim, Qt::KeepAspectRatio));
    } else {
        reader.setScaledSize(QSize(kMaxDim, kMaxDim));
    }
    const QImage img = reader.read();
    if (img.isNull()) {
        if (errOut) *errOut = reader.errorString().toStdString();
        return std::nullopt;
    }

    QTemporaryFile tmp(QDir::tempPath() + QStringLiteral("/matugen-svg-XXXXXX.png"));
    tmp.setAutoRemove(false);
    if (!tmp.open()) {
        if (errOut) *errOut = "failed to create temp png file";
        return std::nullopt;
    }
    const QString outPath = tmp.fileName();
    tmp.close();
    if (!img.save(outPath, "PNG")) {
        QFile::remove(outPath);
        if (errOut) *errOut = "failed to write temp png file";
        return std::nullopt;
    }
    return outPath.toStdString();
}

std::string generateDank16VariantJson(
    std::string_view primaryDark,
    std::string_view primaryLight,
    std::string_view surfaceDark,
    std::string_view surfaceLight,
    std::string_view containerDark,
    std::string_view containerLight,
    bool lightMode,
    std::string_view profile) {
    const auto dark = generateDank16Side(primaryDark, surfaceDark, containerDark, false, profile);
    const auto light = generateDank16Side(primaryLight, surfaceLight, containerLight, true, profile);

    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    for (int i = 0; i < 16; ++i) {
        const std::string key = "color" + std::to_string(i);
        yyjson_mut_val* vobj = doc.newObj();
        appendColorInfoObj(doc, vobj, "dark", dark[i]);
        appendColorInfoObj(doc, vobj, "light", light[i]);
        appendColorInfoObj(doc, vobj, "default", lightMode ? light[i] : dark[i]);
        yyjson_mut_obj_add(root, yyjson_mut_strncpy(doc.raw(), key.data(), key.size()), vobj);
    }
    size_t len = 0;
    char* raw = yyjson_mut_write(doc.raw(), YYJSON_WRITE_NOFLAG, &len);
    if (raw == nullptr) {
        return "{}";
    }
    std::string out(raw, len);
    std::free(raw);
    return out;
}

std::string closestAdwaitaAccent(std::string_view primaryHex) {
    const auto argb = parseHexArgb(primaryHex);
    if (!argb.has_value()) {
        return "blue";
    }
    const LabColor c = argbToLab(*argb);
    struct AccentRef {
        const char* name;
        const char* hexes[3];
    };
    static constexpr AccentRef kAccents[] = {
        {"blue", {"#3f8ae5", "#438de6", "#a4caee"}},
        {"green", {"#359e6d", "#51a46e", "#9ad0af"}},
        {"yellow", {"#c88802", "#cc9503", "#e8c866"}},
        {"orange", {"#e25b26", "#e6612f", "#f0a17d"}},
        {"red", {"#d8323e", "#dc3946", "#ed8b92"}},
        {"purple", {"#9842b8", "#9f4bc0", "#cb99dc"}},
        {"pink", {"#d44890", "#d84f96", "#ea9bc3"}},
        {"teal", {"#2190a4", "#2897ab", "#7ac8d5"}},
        {"slate", {"#5e738b", "#657a92", "#a5b5c6"}},
    };

    const char* best = "blue";
    double bestDist = 1e18;
    for (const auto& a : kAccents) {
        for (const char* ref : a.hexes) {
            const auto rArgb = parseHexArgb(ref);
            if (!rArgb.has_value()) continue;
            const LabColor rl = argbToLab(*rArgb);
            const double d = (c.L - rl.L) * (c.L - rl.L) + (c.a - rl.a) * (c.a - rl.a) + (c.b - rl.b) * (c.b - rl.b);
            if (d < bestDist) {
                bestDist = d;
                best = a.name;
            }
        }
    }
    return best;
}

}  // namespace dms::matugen
