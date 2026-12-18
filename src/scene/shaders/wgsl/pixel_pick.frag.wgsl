struct FragmentIn {
    @location(0) @interpolate(flat) id: u32,
}
@fragment fn main(input: FragmentIn) -> @location(0) vec4f {
    return vec4f(f32(input.id & 255u), f32((input.id >> 8u) & 255u),
                 f32((input.id >> 16u) & 255u), f32((input.id >> 24u) & 255u)) / 255.0;
}
