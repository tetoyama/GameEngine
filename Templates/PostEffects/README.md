# PostEffects (Test)

A courtyard with a camera post-effect graph: SSAO (→ blur → composite) → SSR → bloom (bright pass → blur → composite,
ACES) → depth fog → DOF (focus = centre pixel, the red sphere). The scene has a glossy metallic strip (SSR), crates, steps
and a bench (SSAO), emissive spheres (bloom), columns receding to 110 m (fog), and near and far spheres (DOF).

`generate_post_effects.py` writes the full chain by default. `--variant NoPost|SSAO|SSR|Bloom|Fog|DOF` writes the same
scene with no effects or one effect only. The Verification cases cover all of them: `all` (the full chain) plus
`nopost`, `ssao`, `ssr`, `bloom`, `fog` and `dof`, each selecting its variant with `GeneratorArguments: [--variant, X]`
and its own `Scene: Asset/Scene/X.scene`. Every single-effect capture should differ visibly from `nopost`.
