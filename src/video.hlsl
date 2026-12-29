// Draws an NV12/P010 frame: scaling, rotation, YUV->RGB and simple HDR->SDR.
cbuffer C : register(b0) {
    float4 rot;    // 2x2 matrix applied around the picture centre
    float2 crop;   // visible part of the texture
    float trc;     // 0 = SDR, 1 = PQ, 2 = HLG
    float wide;    // 1 = BT.2020 primaries
    float4 r, g, b;  // YUV->RGB rows, offset in w
};
Texture2D<float> texY : register(t0);
Texture2D<float2> texC : register(t1);
SamplerState smp : register(s0);

struct V { float4 pos : SV_Position; float2 uv : TEXCOORD; };

V vs(uint id : SV_VertexID) {
    float2 p = float2(id & 1, id >> 1);
    V o;
    o.pos = float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1);
    float2 c = p - 0.5;
    o.uv = (float2(dot(rot.xy, c), dot(rot.zw, c)) + 0.5) * crop;
    return o;
}

float3 pq(float3 e) {
    float3 p = pow(max(e, 0), 1 / 78.84375);
    return pow(abs(max(p - 0.8359375, 0) / (18.8515625 - 18.6875 * p)), 1 / 0.1593017578125) * (10000.0 / 203.0);
}
float3 hlg(float3 e) {
    float3 s = e <= 0.5 ? e * e / 3 : (exp((e - 0.55991073) / 0.17883277) + 0.28466892) / 12;
    float y = dot(s, float3(0.2627, 0.678, 0.0593));
    return s * pow(max(y, 1e-6), 0.2) * (1000.0 / 203.0);
}
float3 shoulder(float3 c) {
    float m = max(max(c.r, c.g), max(c.b, 1e-6));
    const float k = 0.6;
    float t = m <= k ? m : k + (1 - k) * (m - k) / (m - k + (1 - k));
    return c * (t / m);
}

float4 ps(V i) : SV_Target {
    // Four taps keep heavily downscaled pictures from shimmering.
    float2 dx = ddx(i.uv) * 0.25, dy = ddy(i.uv) * 0.25;
    float y = (texY.Sample(smp, i.uv + dx + dy) + texY.Sample(smp, i.uv + dx - dy) +
               texY.Sample(smp, i.uv - dx + dy) + texY.Sample(smp, i.uv - dx - dy)) * 0.25;
    float4 yuv = float4(y, texC.Sample(smp, i.uv), 1);
    float3 c = float3(dot(r, yuv), dot(g, yuv), dot(b, yuv));
    if (trc > 0) {
        c = trc < 1.5 ? pq(c) : hlg(saturate(c));
        if (wide > 0) {
            c = float3(dot(c, float3(1.6605, -0.5876, -0.0728)), dot(c, float3(-0.1246, 1.1329, -0.0083)),
                       dot(c, float3(-0.0182, -0.1006, 1.1187)));
        }
        c = pow(saturate(shoulder(max(c, 0))), 1 / 2.2);
    }
    return float4(saturate(c), 1);
}
