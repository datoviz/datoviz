// datoviz-builtin-shader: scene.primitive query_u32 fragment v1

struct FragmentIn {
    @location(0) @interpolate(flat) id: u32,
}

@fragment
fn main(input: FragmentIn) -> @location(0) u32 {
    // ID zero marks content that renders nothing (transparent or hidden); it never occludes.
    if (input.id == 0u) {
        discard;
    }
    return input.id;
}
