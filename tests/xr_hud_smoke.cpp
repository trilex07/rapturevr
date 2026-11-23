// E069: text layer geometry (src/xr_hud.h Place) and why the E067 per-eye affine move could not fuse long lines in the
// canted eyes (E055: ±9.05°, symmetric ±52.45° x ±53°).
#include "xr_hud.h"

#include <cmath>
#include <cstdio>
#include <initializer_list>

namespace {
int failures = 0;
void Check(bool ok, const char* what, double a = 0, double b = 0)
{
    if (!ok) { ++failures; std::printf("FAIL %s (%.5f %.5f)\n", what, a, b); }
}
constexpr double pi = 3.14159265358979323846;
double Deg(double r) { return r * 180 / pi; }
double Rad(double d) { return d * pi / 180; }

// Head-frame direction of a pixel offset (tangent units) in an eye canted by `cantDeg` about +Y (positive = left).
void HeadDir(double cantDeg, double tx, double ty, double& yaw, double& pitch)
{
    const double c = Rad(cantDeg);
    const double x = tx, y = ty, z = -1;                       // eye frame, -z forward
    const double hx = x * std::cos(c) + z * std::sin(c);       // rotate about +Y
    const double hz = -x * std::sin(c) + z * std::cos(c);
    yaw = Deg(std::atan2(hx, -hz));
    pitch = Deg(std::atan2(y, std::sqrt(hx * hx + hz * hz)));
}
}

int main()
{
    // 1. Layer placement: the anchor sits belowDeg under the gaze at distM; the 0.10..0.90 band spans widthDeg.
    for (double below : {12.0, 15.0, 20.0}) for (double dist : {2.0, 3.0, 5.0}) {
        xrhud::Geometry g; g.belowDeg = below; g.distM = dist; g.widthDeg = 34;
        const double aspect = 3824.0 / 3744.0;
        const xrhud::Quad q = xrhud::Place(g, aspect);
        const double p = -Rad(below);
        const double upY = std::cos(p), upZ = std::sin(p);
        const double off = (g.anchorY - 0.5) * q.h;
        const double ax = q.px, ay = q.py - upY * off, az = q.pz - upZ * off;
        const double d = std::sqrt(ax * ax + ay * ay + az * az);
        Check(std::fabs(d - dist) < 1e-4, "anchor distance", d, dist);
        Check(std::fabs(Deg(std::atan2(ay, -az)) + below) < 1e-3, "anchor pitch", Deg(std::atan2(ay, -az)), -below);
        // band edges (canvas x 0.10 / 0.90 at the anchor row) seen from the head
        const double halfBand = 0.4 * q.w;
        const double wDeg = 2 * Deg(std::atan2(halfBand, dist));
        Check(std::fabs(wDeg - 34) < 1e-3, "band width", wDeg, 34);
        Check(std::fabs(q.h / q.w - aspect) < 1e-5, "aspect", q.h / q.w, aspect);
        // the quad faces the anchor direction: orientation = rotation about +X by the pitch
        Check(std::fabs(q.qx - std::sin(p / 2)) < 1e-6 && std::fabs(q.qw - std::cos(p / 2)) < 1e-6, "orientation");
    }

    // 2. E067 affine move (documentation of the L4 complaint): the same pixel offset from the anchor in both canted eyes
    // is a different head direction. Anchor 17° below at the fused point; line end 20° right of it.
    const double cant = 9.05;
    double worst = 0;
    for (double endYaw : {-20.0, 20.0}) {
        // tangent of the anchor in each eye (head point at yaw 0, pitch -17, far enough to ignore the IPD here)
        double tyA[2], txA[2], tyE[2], txE[2];
        for (int e = 0; e < 2; ++e) {
            const double c = Rad(e == 0 ? cant : -cant);   // left eye turned left (+), right eye turned right (-)
            auto toEye = [&](double yawDeg, double pitchDeg, double& tx, double& ty) {
                const double hy = Rad(yawDeg), hp = Rad(pitchDeg);
                const double X = -std::sin(hy) * std::cos(hp) * -1, Y = std::sin(hp), Z = -std::cos(hy) * std::cos(hp);
                const double ex = X * std::cos(c) - Z * std::sin(c), ez = X * std::sin(c) + Z * std::cos(c);
                tx = ex / -ez; ty = Y / -ez;
            };
            toEye(0, -17, txA[e], tyA[e]);
            toEye(endYaw, -17, txE[e], tyE[e]);
        }
        // affine: offset taken from the left eye, applied unchanged in the right eye
        const double dx = txE[0] - txA[0], dy = tyE[0] - tyA[0];
        double yawL, pitchL, yawR, pitchR;
        HeadDir(cant, txA[0] + dx, tyA[0] + dy, yawL, pitchL);
        HeadDir(-cant, txA[1] + dx, tyA[1] + dy, yawR, pitchR);
        const double vdis = std::fabs(pitchL - pitchR);
        worst = vdis > worst ? vdis : worst;
        std::printf("E067 affine, line end %+.0f deg: vertical disparity %.2f deg, horizontal %.2f deg\n", endYaw, vdis, std::fabs(yawL - yawR));
    }
    Check(worst > 0.5, "the affine per-eye move has visible vertical disparity at the line ends", worst);
    std::printf(failures ? "xr_hud: %d failures\n" : "xr_hud: all checks passed\n", failures);
    return failures ? 1 : 0;
}
