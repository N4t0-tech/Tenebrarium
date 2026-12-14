#version 330

in vec2 fragTexCoord;
in vec4 fragColor;

uniform sampler2D texture0;
uniform float brightness;
uniform float vignetteStrength;
uniform float scanlineStrength;
uniform float curvature;
uniform float scanlineFreq;

out vec4 finalColor;

// Barrel distortion para simular curvatura de tubo CRT
vec2 crtCurve(vec2 uv) {
    uv = uv * 2.0 - 1.0;
    vec2 offset = abs(uv.yx) / vec2(7.0, 5.0) * curvature;
    uv = uv + uv * offset * offset;
    return uv * 0.5 + 0.5;
}

void main() {
    vec2 curved = crtCurve(fragTexCoord);

    // Las esquinas fuera de la curva → negro
    if (curvature > 0.001 && (curved.x < 0.0 || curved.x > 1.0 ||
                              curved.y < 0.0 || curved.y > 1.0)) {
        finalColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    // Curvatura sutil en el muestreo
    vec2 sampleUv = mix(fragTexCoord, curved, 0.25);
    vec4 color = texture(texture0, sampleUv);

    // Scanlines en espacio de celda: la frecuencia llega desde C++ para que no
    // aparezca muaré al reescalar la ventana o la captura
    float scanline = sin(curved.y * scanlineFreq * 6.2831853) * scanlineStrength;
    color.rgb -= scanline;

    // Viñeta suave: el borde nunca baja del 75% y su intensidad es ajustable
    vec2 vig = curved * (1.0 - curved.yx);
    float falloff = pow(clamp(vig.x * vig.y * 16.0, 0.0, 1.0), 0.25);
    color.rgb *= mix(1.0, mix(0.75, 1.0, falloff), vignetteStrength);
    color.rgb *= brightness;

    finalColor = color * fragColor;
}
