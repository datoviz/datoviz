struct FragmentIn {
    @location(0) @interpolate(flat) id: u32,
    @location(1) corner: vec2f,
    @location(2) size: f32,
}
@fragment fn main(input: FragmentIn) -> @location(0) vec4f {
    let size = max(input.size, 0.0);
    if (length(input.corner * max(size + 4.0, 1.0) * 0.5) > 0.5 * size) { discard; }
    return vec4f(f32(input.id & 255u), f32((input.id >> 8u) & 255u),
                 f32((input.id >> 16u) & 255u), f32((input.id >> 24u) & 255u)) / 255.0;
}
