# Choose a visual family

Pick the visual whose primitive and data layout match your task.

!!! info "At a glance"

    **Status:** Built-in families are supported unless their reference page says experimental
    **Languages:** The same family constructors and attribute contracts apply in Python and C
    **Input:** Geometry, regular fields, labels, or text with known item/grid structure
    **Result:** A family choice that preserves batching, coordinates, and scientific meaning

## Task workflow

Start from the geometry and data layout you have, not from a plot name. Use point or marker for independent 2D samples, path or segment for lines, image or volume for sampled fields, mesh or sphere for 3D surfaces and objects, text for strings, and labels for categorical integer fields.

!!! important "Choose for batching"

    Choose the visual family that lets you group the largest useful set of similar items. A typical Datoviz scene has a few visuals with many items in each. Split items only when they need different visual families, materials, transforms, panels, or update schedules.

The examples below show the main data-shape choices. Each image links to the complete canonical
example; use the decision matrix for neighboring or more specialized families.

<div class="dvz-output-grid">
  <figure class="dvz-output-example">
    <a href="../../examples/visuals/point/">
      <img src="../../assets/gallery/v0.4/visuals/visuals_point.webp"
           alt="Dense colored samples rendered with the point visual" loading="lazy">
    </a>
    <figcaption><strong>Point</strong> — dense independent samples.</figcaption>
  </figure>
  <figure class="dvz-output-example">
    <a href="../../examples/visuals/marker/">
      <img src="../../assets/gallery/v0.4/visuals/visuals_marker.webp"
           alt="Samples rendered with several marker symbols" loading="lazy">
    </a>
    <figcaption><strong>Marker</strong> — symbolic point samples.</figcaption>
  </figure>
  <figure class="dvz-output-example">
    <a href="../../examples/visuals/path/">
      <img src="../../assets/gallery/v0.4/visuals/visuals_path.webp"
           alt="Connected colored curves rendered with the path visual" loading="lazy">
    </a>
    <figcaption><strong>Path</strong> — connected curves and trajectories.</figcaption>
  </figure>
  <figure class="dvz-output-example">
    <a href="../../examples/visuals/image/">
      <img src="../../assets/gallery/v0.4/visuals/visuals_image.webp"
           alt="A regular two-dimensional scalar field rendered as an image" loading="lazy">
    </a>
    <figcaption><strong>Image</strong> — regular 2D sampled fields.</figcaption>
  </figure>
  <figure class="dvz-output-example">
    <a href="../../examples/visuals/mesh/">
      <img src="../../assets/gallery/v0.4/visuals/visuals_mesh.webp"
           alt="A shaded triangulated surface rendered with the mesh visual" loading="lazy">
    </a>
    <figcaption><strong>Mesh</strong> — triangulated surfaces and objects.</figcaption>
  </figure>
  <figure class="dvz-output-example">
    <a href="../../examples/visuals/sphere/">
      <img src="../../assets/gallery/v0.4/visuals/visuals_sphere.webp"
           alt="Lit three-dimensional balls rendered with the sphere visual" loading="lazy">
    </a>
    <figcaption><strong>Sphere</strong> — 3D balls with world-space radii.</figcaption>
  </figure>
  <figure class="dvz-output-example">
    <a href="../../examples/visuals/volume/">
      <img src="../../assets/gallery/v0.4/visuals/visuals_volume.webp"
           alt="A three-dimensional sampled field rendered as a volume" loading="lazy">
    </a>
    <figcaption><strong>Volume</strong> — regular 3D sampled fields.</figcaption>
  </figure>
  <figure class="dvz-output-example">
    <a href="../../examples/visuals/text/">
      <img src="../../assets/gallery/v0.4/visuals/visuals_text.webp"
           alt="Several retained strings rendered with the text visual" loading="lazy">
    </a>
    <figcaption><strong>Text</strong> — human-readable retained strings.</figcaption>
  </figure>
</div>

## Decision matrix

| Data shape | Usually use | Reference | Canonical gallery |
| --- | --- | --- | --- |
| Dense scatter samples or point clouds | Point | [Point](../reference/visual-families/point.md) | [Point](../examples/visuals/point.md) |
| Point samples that need symbolic shapes | Marker | [Marker](../reference/visual-families/marker.md) | [Marker](../examples/visuals/marker.md) |
| Screen-aligned sparse raster cells | Pixel | [Pixel](../reference/visual-families/pixel.md) | [Pixel](../examples/visuals/pixel.md) |
| Experimental Gaussian footprints | Splat | [Splat](../reference/visual-families/splat.md) | [Splat](../examples/visuals/splat.md) |
| Connected polylines, curves, or trajectories | Path | [Path](../reference/visual-families/path.md) | [Path](../examples/visuals/path.md) |
| Independent line segments | Segment | [Segment](../reference/visual-families/segment.md) | [Segment](../examples/visuals/segment.md) |
| Arrow or vector-field glyphs | Vector | [Vector](../reference/visual-families/vector.md) | [Vector](../examples/visuals/vector.md) |
| Simple triangle or line batches | Primitive | [Primitive](../reference/visual-families/primitive.md) | [Primitive](../examples/visuals/primitive.md) |
| 2D sampled scalar/color field | Image | [Image](../reference/visual-families/image.md) | [Image](../examples/visuals/image.md) |
| Integer label field or segmentation mask | Labels | [Labels](../reference/visual-families/labels.md) | [Labels](../examples/visuals/labels.md) |
| 3D sampled scalar field | Volume | [Volume](../reference/visual-families/volume.md) | [Volume](../examples/visuals/volume.md) |
| Triangulated surface or textured object | Mesh | [Mesh](../reference/visual-families/mesh.md) | [Mesh](../examples/visuals/mesh.md) |
| Many copies of the same 3D object | Mesh with `instance_transform` | [Mesh](../reference/visual-families/mesh.md) | [Mesh Instance Selection](../examples/features/selection-mesh-instances.md) |
| 3D balls, atoms, or particles with world-space radius | Sphere | [Sphere](../reference/visual-families/sphere.md) | [Sphere](../examples/visuals/sphere.md) |
| Human-readable retained strings | Text | [Text](../reference/visual-families/text.md) | [Text](../examples/visuals/text.md) |
| Low-level font-atlas quads | Glyph | [Glyph](../reference/visual-families/glyph.md) | [Glyph](../examples/visuals/glyph.md) |

The constructor names in the table are available from both `import datoviz as dvz` and the C API.
The table selects a family only; its reference page remains authoritative for attribute names,
dtypes, shapes, and required resources.

## Compare neighboring choices

Use `dvz_point()` for dense circular marks when shape does not carry meaning. Use `dvz_marker()`
when different symbols are part of the encoding. Use `dvz_pixel()` when every item should occupy a
screen-aligned square cell. Use `dvz_sphere()` when each item has a 3D world-space radius and should
participate in lighting/depth as a sphere. Use `dvz_splat()` only for the experimental Gaussian
footprint path.

Use `dvz_path()` when consecutive vertices form a connected curve. Use `dvz_segment()` when each
line is independent and has its own endpoints. Use `dvz_vector()` when the visual should encode a
direction or displacement with arrow-like glyphs.

Use `dvz_image()` for regular 2D sampled fields and textures. Use `dvz_labels()` for integer label
fields that need categorical colors, background IDs, hidden IDs, selection, or boundaries. Use
`dvz_volume()` when the field is truly 3D and should be sampled as a volume rather than sliced into
independent images.

Use `dvz_primitive()` for simple explicit triangle or line batches when you do not need mesh
materials, normals, texture coordinates, or instancing. Use `dvz_mesh()` for surfaces and objects
with real geometry contracts, especially when normals, materials, texture coordinates, or repeated
instances matter.

Use `dvz_text()` for semantic strings and annotation text. `dvz_labels()` is not a per-string label
API; it renders categorical sampled fields. Use `dvz_glyph()` only when you need low-level control
over atlas glyph quads.


## Planar polygons and maps

Use `dvz_polygon()` with `dvz_polygon_composite()` for one filled region with optional holes and an outline. Use `dvz_polygons()` with `dvz_polygons_composite()` for a collection with per-region colors, IDs, visibility, and stroke widths. See the [polygon example](../examples/composites/polygon.md) and [choropleth](../examples/showcases/choropleth.md).

Polygon fill and stroke are unlit 2D paint: panel lights do not change data colors. RGBA colors use sRGB-authored RGB and linear alpha; source-over blending runs in linear light. Both roles remain in the same composition policy when alpha changes between 0, a fractional value, and 255. Paint does not test or write scene depth and does not supply scene occlusion or AO surfaces.

The default `DVZ_POLYGON_ORDER_ITEMS` paints each region's fill and then its outline, following append order. A later overlapping region can cover an earlier region's outline, just as if the regions had been added as individual polygons. For a map where all boundaries should remain above every fill, select `DVZ_POLYGON_ORDER_COLLECTION` with `dvz_polygon_composite_set_order(composite, DVZ_POLYGON_ORDER_COLLECTION)`. This view setting persists through geometry and style updates.

Paint is composed after the world/volume scene and before UI overlays. Use attachment `z_layer` to order paint objects within that composition phase; it does not reorder unrelated phases. To interleave a raster image with polygons, opt the image into paint using `dvz_visual_set_paint(image, true)` and then set its attachment order. A polygon's generated fill and stroke stay together within their parent attachment order.

Change topology, colors, visibility, and stroke style through the semantic polygon APIs. Those fields are regenerated on the `"fill"` and `"stroke"` visuals. Advanced role access does not transfer ownership of those fields; supported presentation choices belong to the view and persist across refreshes. The semantic owner fixes paint composition on both roles: `dvz_visual_set_paint(role, false)` returns an error. Lit materials, depth cueing, additive blending, and mask/OIT alpha modes are invalid for paint and produce validation diagnostics. Paint remains unlit, depth-free source-over. For a physical lit surface, triangulate with `dvz_triangulate_polygon()`, upload with `dvz_mesh_set_geometry()`, and choose mesh material, alpha, and depth policies explicitly.

In the published RC3 release, rendered paint queries are unsupported and return `DVZ_QUERY_STATUS_UNSUPPORTED_VISUAL_FAMILY` for a panel containing any visible drawable paint, including outside a polygon and inside its holes. Hidden or empty paint, paint without enabled draw spans, and paint with provably zero effective material alpha are exempt. Storing region IDs does not make them pickable in RC3. The unreleased RC4 development source adds GPU polygon picking: a hover or click reports the semantic ID of the topmost covered region, natively and in WebGPU, once the `"fill"` and `"stroke"` roles have item query capability. Images opted into paint still make paint queries unsupported. See [queries](../reference/queries.md#ordered-paint-queries) for the exact statuses.

## Important details

Visual families are lower-level than plotting functions. A composed chart may use several visuals
plus adornments. Keep those compositions in examples and use How-To pages for the reusable workflow.

Attributes are per-visual arrays. Put as many homogeneous items as possible into those arrays so a
single visual can drive a large GPU batch.

For many similar 3D meshes, such as a field of cubes or repeated glyph-like solids, use one mesh
visual with shared geometry and upload one `"instance_transform"` matrix per copy. Do not create one
mesh visual per cube unless each cube needs a distinct material, lifetime, or update schedule.

Split data into multiple visuals only when the split changes one of these contracts:

- Visual family or topology.
- Panel or coordinate transform.
- Material, texture, lighting, depth, or blending policy.
- Update schedule or lifetime.
- Query/picking capability or selection policy.

If the difference is only per-item color, size, radius, symbol, category, or transform, prefer one
visual with per-item attributes.

## Common mistakes

- Using mesh for point clouds; use point, marker, sphere, or splat depending on visual weight.
- Using image for sparse cells; use pixel or primitive when every cell is independent geometry.
- Creating one visual per data item instead of one visual containing many items.
- Using labels for ordinary strings; use text or annotation labels instead.
- Using primitive when the data already has mesh semantics such as normals, UVs, materials, or
  repeated instances.

## Next steps

- [Add visuals to a panel](add-a-visual.md)
- [Use sampled fields and textures](use-sampled-fields.md)
- [Add text, labels, and annotations](add-annotations.md)
- [Visual families reference](../reference/visual-families/index.md)

??? example "Complete and related examples"

    - Canonical complete example: [Point](../examples/visuals/point.md) - Source: `examples/c/visuals/point.c`
    - Additional source directory: `examples/c/visuals/`
    - Gallery index: [Visual examples](../examples/visuals.md)
    - Manifest: `examples/c/MANIFEST.yaml`
