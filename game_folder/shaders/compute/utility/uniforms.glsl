uniform float iFracScale;
uniform float iFracAng1;
uniform float iFracAng2;
uniform vec3 iFracShift;
uniform vec3 iFracCol;
uniform vec3 iMarblePos;
uniform float iMarbleRad;
uniform float iFlagScale;
uniform vec3 iFlagPos;
uniform int FRACTAL_ITER;
uniform int MARBLE_MODE;
uniform float time;
uniform int iFrame;

uniform float PBR_METALLIC;
uniform float PBR_ROUGHNESS;

uniform vec3 BACKGROUND_COLOR;
uniform vec3 LIGHT_DIRECTION;
uniform vec3 LIGHT_COLOR;
uniform bool SHADOWS_ENABLED; 

uniform float gamma_material;
uniform float gamma_sky;
uniform float gamma_camera;

uniform bool FRACTAL_GLOW;
uniform bool FLAG_GLOW;

//the FPV drone (FPV_DRONE.md): world position, local axes, game units per metre, a motor hub
//(metres, |x| y |z|), the props by quadrant (0 still, 1 spinning, 2 gone) and their angles
uniform vec3 iDronePos;
uniform mat3 iDroneRot;
uniform float iDroneScale;
uniform vec3 iDroneMotor;
uniform float iDronePropRad;
uniform vec4 iDroneProps;
uniform vec4 iDronePropAng;
//a kamikaze blast's fireball: centre and radius (0 = none), and its glow
uniform vec4 iBlast;
uniform float iBlastGlow;
