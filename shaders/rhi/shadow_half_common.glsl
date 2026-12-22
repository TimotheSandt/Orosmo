// G1312 : voies de la tuile des ombres à demi-résolution (kHalfShadowTile), les mêmes pour shadow_half.comp qui l'écrit et
// shadow_upsample.glsl qui la lit : 0 la directionnelle, puis les projecteurs, puis les ombres omnidirectionnelles, dans l'ordre du
// bloc des ombres. À inclure après shadow_receiver.glsl.
#ifndef OROSMO_SHADOW_HALF_COMMON_GLSL
#define OROSMO_SHADOW_HALF_COMMON_GLSL

#define OROSMO_SHADOW_HALF_LIGHTS 4

// Lumière de la voie `channel` ; -1 : aucune.
int orosmoHalfShadowLight(int channel)
{
    if (channel == 0)
    {
        return int(orosmoShadows.directional.x);
    }
    const int spots = int(orosmoShadows.atlas.z);
    const int local = channel - 1;
    if (local < spots)
    {
        return int(orosmoShadows.spotParams[local].x);
    }
    return local - spots < int(orosmoShadows.points.x) ? int(orosmoShadows.pointParams[local - spots].x) : -1;
}

#endif
