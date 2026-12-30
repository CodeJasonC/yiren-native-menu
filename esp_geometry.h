#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace esp_geometry
{
constexpr float pi = 3.14159265358979323846f;
constexpr std::size_t maxShapeLines = 128;

struct Vec3 { float x = 0, y = 0, z = 0; };
struct Quat { float x = 0, y = 0, z = 0, w = 1; };
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x*s, a.y*s, a.z*s}; }
inline float dot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
inline Vec3 cross(Vec3 a, Vec3 b)
{ return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x}; }
inline float length(Vec3 a) { return std::sqrt(dot(a,a)); }
inline Vec3 unit(Vec3 a) { const float n=length(a); return n>0.00001f ? a*(1.f/n) : Vec3{0,1,0}; }
inline bool finite(Vec3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }
inline Vec3 rotate(Quat q, Vec3 p)
{
    const Vec3 v{q.x,q.y,q.z};
    const Vec3 t=cross(v,p)*2.f;
    return p+t*q.w+cross(v,t);
}
inline Quat multiply(Quat a, Quat b)
{
    return {a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,
            a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
            a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w,
            a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z};
}

struct Shape
{
    int type = -1;
    Vec3 position;
    Quat rotation;
    float scale = 1;
    Vec3 half, innerHalf, start, end;
    float radius = 0, height = 0, innerRadius = 0, angleDegrees = 0;
};

inline bool sameGeometry(const Shape &a,const Shape &b)
{
    const auto same=[](Vec3 x,Vec3 y) { return x.x==y.x && x.y==y.y && x.z==y.z; };
    return a.type==b.type && a.scale==b.scale && same(a.half,b.half) && same(a.innerHalf,b.innerHalf) &&
        same(a.start,b.start) && same(a.end,b.end) && a.radius==b.radius && a.height==b.height &&
        a.innerRadius==b.innerRadius && a.angleDegrees==b.angleDegrees;
}
struct Line { Vec3 a,b; };
inline Vec3 worldPoint(const Shape &s, Vec3 p) { return s.position+rotate(s.rotation,p*s.scale); }
inline Vec3 boundCenter(const Shape &s)
{ return s.type==8 ? worldPoint(s,(s.start+s.end)*.5f) : s.position; }
inline float boundRadius(const Shape &s)
{
    float r=-1;
    switch (s.type)
    {
    case 0: case 6: r=length(s.half); break;
    case 1: r=s.radius; break;
    case 2: r=s.radius+s.height*.5f; break;
    case 4: case 5: r=std::sqrt(s.radius*s.radius+s.height*s.height*.25f); break;
    case 8: r=s.radius+length(s.end-s.start)*.5f; break;
    }
    return r<0 ? -1.f : r*s.scale;
}

inline void appendLine(const Shape &s, std::vector<Line> &out, Vec3 a, Vec3 b)
{
    if (out.size()<maxShapeLines)
        out.push_back({worldPoint(s,a),worldPoint(s,b)});
}
inline void arc(const Shape &s, std::vector<Line> &out, Vec3 center, Vec3 u, Vec3 v,
                float radius, float begin, float end, int steps)
{
    Vec3 previous=center+(u*std::cos(begin)+v*std::sin(begin))*radius;
    for (int i=1;i<=steps;++i)
    {
        const float angle=begin+(end-begin)*static_cast<float>(i)/steps;
        const Vec3 next=center+(u*std::cos(angle)+v*std::sin(angle))*radius;
        appendLine(s,out,previous,next);
        previous=next;
    }
}
inline void box(const Shape &s, std::vector<Line> &out, Vec3 h)
{
    Vec3 points[8];
    for (int i=0;i<8;++i)
        points[i]={(i&1)?h.x:-h.x,(i&2)?h.y:-h.y,(i&4)?h.z:-h.z};
    for (int i=0;i<8;++i)
        for (int bit=1;bit<=4;bit<<=1)
            if (!(i&bit)) appendLine(s,out,points[i],points[i|bit]);
}
inline void capsule(const Shape &s, std::vector<Line> &out, Vec3 a, Vec3 b, bool caps)
{
    const Vec3 axis=unit(b-a);
    const Vec3 u=unit(cross(axis,std::fabs(axis.y)<.9f ? Vec3{0,1,0} : Vec3{1,0,0}));
    const Vec3 v=cross(axis,u);
    arc(s,out,a,u,v,s.radius,0,2*pi,16);
    arc(s,out,b,u,v,s.radius,0,2*pi,16);
    for (Vec3 side : {u,v,u*-1.f,v*-1.f})
        appendLine(s,out,a+side*s.radius,b+side*s.radius);
    if (caps)
        for (Vec3 side : {u,v})
        {
            arc(s,out,a,side,axis*-1.f,s.radius,0,pi,8);
            arc(s,out,b,side,axis,s.radius,0,pi,8);
        }
}
inline std::vector<Line> wireframe(const Shape &s)
{
    std::vector<Line> out;
    out.reserve(maxShapeLines);
    switch (s.type)
    {
    case 0: box(s,out,s.half); break;
    case 6: box(s,out,s.half); box(s,out,s.innerHalf); break;
    case 1:
        arc(s,out,{}, {1,0,0},{0,1,0},s.radius,0,2*pi,24);
        arc(s,out,{}, {1,0,0},{0,0,1},s.radius,0,2*pi,24);
        arc(s,out,{}, {0,1,0},{0,0,1},s.radius,0,2*pi,24);
        break;
    case 2: case 4:

        capsule(s,out,{0,-s.height*.5f,0},{0,s.height*.5f,0},s.type==2);
        break;
    case 8: capsule(s,out,s.start,s.end,true); break;
    case 5:
    {

        const float halfAngle=s.angleDegrees*pi/360.f;
        const int steps=std::clamp(static_cast<int>(std::ceil(s.angleDegrees/15.f)),4,24);
        for (float y : {-s.height*.5f,s.height*.5f})
        {
            for (float r : {s.innerRadius,s.radius})
                if (r>0) arc(s,out,{0,y,0},{0,0,1},{1,0,0},r,-halfAngle,halfAngle,steps);
            for (float angle : {-halfAngle,halfAngle})
            {
                const Vec3 dir{std::sin(angle),0,std::cos(angle)};
                appendLine(s,out,Vec3{0,y,0}+dir*s.innerRadius,Vec3{0,y,0}+dir*s.radius);
            }
        }
        for (float angle : {-halfAngle,halfAngle})
            for (float r : {s.innerRadius,s.radius})
                appendLine(s,out,{r*std::sin(angle),-s.height*.5f,r*std::cos(angle)},
                                 {r*std::sin(angle),s.height*.5f,r*std::cos(angle)});
        break;
    }
    }
    return out;
}
}
