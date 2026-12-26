# render-addon

Example of a rendering addon, `block-field`: a landscape of columns that the GPU makes once, keeps in its own memory, culls at each frame and
draws with one indirect call. The site explains it step by step, with a voxel world as the goal: "Écrire un addon de rendu"
(`/guides/avance/addon-de-rendu/`).

```bash
orosmo addon add <engine>/examples/render-addon     # in a project; the landscape is there at the next build
```

The columns rise up to 24 metres around the origin: put the camera above them, or it is inside a column and the picture is plain. In a project of the
`minimal` template: `placeCamera({60.0f, 45.0f, 60.0f}, {0.0f, 10.0f, 0.0f});`.

| File | What it shows |
| --- | --- |
| `src/block_field.cpp` | capabilities asked first, kept buffers, compute pass before the scene, graph kept between frames, indirect draw, lights and shadows of the engine |
| `shaders/columns.comp` | generation from a cell and a seed |
| `shaders/cull.comp` | frustum culling that fills the draw command |
| `shaders/columns.vert` | vertices without a vertex buffer, outputs read by the engine's `mesh.frag` |

Settings: the component `block_field.Field` (`side`, `seed`, `height`) on an entity. It uses only `app` and `renderer`, and needs compute shaders and indirect
draws; without them the game runs without the landscape. It casts no shadow.
