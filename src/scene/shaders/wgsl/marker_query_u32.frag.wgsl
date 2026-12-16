struct FragmentIn {
    @builtin(position) position: vec4f,
    @location(0) @interpolate(flat) id: u32,
    @location(1) @interpolate(flat) alpha: f32,
    @location(2) @interpolate(flat) center: vec2f,
    @location(3) @interpolate(flat) radius: f32,
}

@fragment
fn main(input: FragmentIn) -> @location(0) u32 {
    if (input.id == 0u || !(input.alpha > 0.0) || input.alpha > 3.402823466e38) { discard; }
    if (!(distance(input.position.xy, input.center) <= input.radius)) { discard; }
    return input.id;
}
