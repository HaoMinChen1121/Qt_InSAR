#pragma once
#include <cmath>

namespace tops {
struct Vec {
    double x,y,z;
    Vec operator+(Vec b) const { return {x+b.x,y+b.y,z+b.z}; }
    Vec operator-(Vec b) const { return {x-b.x,y-b.y,z-b.z}; }
    Vec operator*(double k) const { return {x*k,y*k,z*k}; }
    double dot(Vec b) const { return x*b.x+y*b.y+z*b.z; }
    double norm() const { return std::sqrt(dot(*this)); }
    Vec cross(Vec b) const { return {y*b.z-z*b.y,z*b.x-x*b.z,x*b.y-y*b.x}; }
};
struct State { Vec pos,vel; };

inline State hermite(State a, State b, double dt, double u) {
    const Vec delta=b.pos-a.pos;
    const Vec c=delta*3-(a.vel*2+b.vel)*dt;
    const Vec d=(a.vel+b.vel)*dt-delta*2;
    return {a.pos+a.vel*(dt*u)+c*(u*u)+d*(u*u*u),
            a.vel+(c*(2*u)+d*(3*u*u))*(1/dt)};
}

// Right-looking Sentinel-1. Intersect the zero-Doppler range circle with
// a WGS84 ellipsoid expanded by the local terrain height (metres).
inline bool ground(State m, double range, double height, Vec& p) {
    if (!std::isfinite(range)||!std::isfinite(height)||!std::isfinite(m.pos.norm())||!std::isfinite(m.vel.norm())||!(range>0 && m.vel.norm()>0)) return false;
    const Vec v=m.vel*(1/m.vel.norm());
    Vec nadir=v*m.pos.dot(v)-m.pos;
    if (!(nadir.norm()>0)) return false;
    nadir=nadir*(1/nadir.norm());
    const Vec right=nadir.cross(v);
    const double a=6378137+height, b=6356752.314245+height;
    double lo=0, hi=1.5707963267948966;
    for (int i=0;i<45;++i) {
        const double angle=(lo+hi)*0.5;
        p=m.pos+(nadir*std::cos(angle)+right*std::sin(angle))*range;
        const double err=(p.x*p.x+p.y*p.y)/(a*a)+p.z*p.z/(b*b)-1;
        if (std::abs(err)<1e-12) return true;
        if (err<0) lo=angle; else hi=angle;
    }
    return false;
}

// Solve (P-S(t)).V(t)=0 using seconds relative to the slave burst start.
template<class Orbit>
bool project(Vec p, Orbit orbit, double& t, double& range) {
    for (int i=0;i<10;++i) {
        State s;
        if (!orbit(t,s) || !(s.vel.dot(s.vel)>0)) return false;
        const Vec los=p-s.pos;
        const double step=los.dot(s.vel)/s.vel.dot(s.vel);
        if (!std::isfinite(step) || std::abs(step)>5) return false;
        if (std::abs(step)<1e-8) { range=los.norm(); return true; }
        t+=step;
    }
    return false;
}
}
