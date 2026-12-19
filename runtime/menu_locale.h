// The panel font is ASCII. Localize display text only, keeping profile keys, game input codes and
// screenshot names stable. Missing strings fall back to the source language.
#pragma once
#include <string.h>
#include "cfg.h"

static int menu_spanish(void) { return !strcmp(cfg_value("PLUCKOMP_MENU_LANG"), "es"); }

static const char *menu_label(const char *name) {
    if (!menu_spanish()) return name;
    static const struct { const char *en, *es; } labels[] = {
        {"RESUME","CONTINUAR"}, {"SETTINGS","AJUSTES"}, {"QUIT GAME","SALIR DEL JUEGO"},
        {"GAME","JUEGO"}, {"DISPLAY","PANTALLA"}, {"GRAPHICS","GRAFICOS"}, {"CONTROLS","MANDO"},
        {"F1 TO CLOSE","F1 PARA CERRAR"}, {"RESTART TO APPLY","REINICIA EL JUEGO"},
        {"CONSOLE MODE","MODO DE CONSOLA"}, {"LANGUAGE","IDIOMA DEL JUEGO"}, {"MENU LANGUAGE","IDIOMA DEL MENU"},
        {"MENU SIZE","TAMANO DEL MENU"}, {"RUN IN BACKGROUND","JUGAR EN SEGUNDO PLANO"},
        {"GAMEPAD IN BACKGROUND","MANDO EN SEGUNDO PLANO"}, {"FPS OVERLAY","MOSTRAR FPS"},
        {"WINDOW MODE","MODO DE VENTANA"}, {"GAME ASPECT","FORMATO DEL JUEGO"}, {"PICTURE FIT","AJUSTE DE IMAGEN"},
        {"WINDOW SIZE","RESOLUCION"}, {"FRAME LIMIT","LIMITE DE FPS"}, {"VSYNC","SINCRONIZACION VERTICAL"},
        {"DYNAMIC RESOLUTION","RESOLUCION DINAMICA"}, {"UPSCALER","REESCALADO"}, {"FSR SHARPNESS","NITIDEZ FSR"},
        {"ANISOTROPIC FILTERING","FILTRO ANISOTROPICO"}, {"3D RENDER SCALE","ESCALA 3D"},
        {"BRIGHTNESS","BRILLO"}, {"SATURATION","SATURACION"}, {"MASTER VOLUME","VOLUMEN GENERAL"},
        {"MUTE IN BACKGROUND","SILENCIO AL SALIR"}, {"GAME MIX","AUDIO DEL JUEGO"},
        {"MUSIC","MUSICA"}, {"VOICES","VOCES"}, {"EFFECTS","EFECTOS"},
        {"MOVIE MIX","AUDIO DE VIDEOS"}, {"OUTPUT DEVICE","SALIDA DE AUDIO"}, {"BUTTON STYLE","ESTILO DE BOTONES"},
        {"RUMBLE","VIBRACION"}, {"MAP CONTROLS","ASIGNAR BOTONES"}, {"LEFT STICK DEAD ZONE","ZONA MUERTA IZQUIERDA"},
        {"RIGHT STICK DEAD ZONE","ZONA MUERTA DERECHA"}, {"INVERT RIGHT STICK X","INVERTIR EJE X DERECHO"},
        {"INVERT RIGHT STICK Y","INVERTIR EJE Y DERECHO"}, {"CONTROLLER","MANDO ACTIVO"},
        {"RIGHT STICK SPEED","VELOCIDAD PALANCA DER."}, {"MOUSE CAMERA","CAMARA CON RATON"},
        {"MOUSE SENSITIVITY","SENSIBILIDAD RATON"}, {"RESET THIS TAB","RESTABLECER PESTANA"},
        {"RESET ALL BINDINGS","RESTABLECER BOTONES"}, {"KEYBOARD","TECLADO"}, {"GAMEPAD","MANDO"},
        {"APPLY","APLICAR"}, {"BACK","VOLVER"}, {"DISCARD","DESCARTAR"}, {"UNSAVED","SIN GUARDAR"},
        {"SAVE FAILED","ERROR AL GUARDAR"}, {"OPEN","ABRIR"}, {"ON","SI"}, {"OFF","NO"}, {"MUTED","SILENCIO"},
        {"WINDOWED","VENTANA"}, {"BORDERLESS","SIN BORDES"}, {"FULLSCREEN","PANTALLA COMPLETA"},
        {"FIT","AJUSTAR"}, {"STRETCH","ESTIRAR"}, {"FAST","RAPIDA"}, {"UNLIMITED","SIN LIMITE"},
        {"HANDHELD","PORTATIL"}, {"DOCKED","BASE"}, {"LOW","BAJA"}, {"STRONG","FUERTE"},
        {"KEEP DISPLAY SETTINGS?","CONSERVAR LOS AJUSTES DE PANTALLA?"},
        {"ENTER / CONFIRM / LEFT CLICK TO SAVE","INTRO / CONFIRMAR / CLIC IZQUIERDO PARA GUARDAR"},
        {"ESC / BACK / RIGHT CLICK TO REVERT","ESC / VOLVER / CLIC DERECHO PARA DESHACER"},
    };
    for (unsigned i = 0; i < sizeof labels / sizeof *labels; i++)
        if (!strcmp(labels[i].en, name)) return labels[i].es;
    return name;
}

static const char *menu_help(const char *key, const char *fallback) {
    if (!menu_spanish()) return fallback;
    static const struct { const char *key, *help; } help[] = {
        {"OPERATION_MODE","Cambia entre consola en base y portatil al reiniciar."},
        {"LANG","Idioma del texto del juego. Auto usa el idioma del sistema. Requiere reiniciar."},
        {"MENU_LANG","Cambia el idioma de este panel sin cambiar el idioma del juego."},
        {"MENU_SCALE","Ajusta el panel en pasos de pixeles enteros hasta el limite de la ventana."},
        {"ASSUME_FOCUS","Desactivado pausa el juego y las cargas hasta que vuelvas a la ventana."},
        {"BACKGROUND_INPUT","Permite usar el mando en segundo plano. El teclado solo funciona en la ventana activa."},
        {"FPS_OVERLAY","Muestra los FPS y el tiempo medio de cada fotograma."},
        {"WINDOW_MODE","Sin bordes usa el escritorio. Pantalla completa usa la resolucion mas cercana. F11 alterna."},
        {"GAME_ASPECT","Los formatos anchos muestran mas a los lados. Requiere reiniciar."},
        {"ASPECT","Ajustar conserva las proporciones. Estirar llena la pantalla."},
        {"WINDOW_SIZE","Tamano de la ventana o resolucion de pantalla completa."},
        {"FPS_LIMIT","Izquierda y derecha ajustan de uno en uno. Confirmar recorre los valores habituales. Mas de 30 FPS puede causar fallos."},
        {"VK_PRESENT","Rapida descarta cuadros sobrantes. Activada espera al monitor. Desactivada puede causar cortes en la imagen."},
        {"DYNAMIC_RES","Reduce la resolucion 3D si la GPU no alcanza los FPS elegidos."},
        {"UPSCALER","FSR 3.1 y DLSS son experimentales. DLSS requiere una RTX y la biblioteca de NVIDIA. Si fallan se usa FSR 1."},
        {"FSR_SHARPNESS","Ajusta la nitidez de FSR. Cero desactiva el filtro."},
        {"ANISO","Mejora las texturas vistas en angulo. Requiere reiniciar."},
        {"SCENE_SCALE","Ajusta la resolucion 3D sin cambiar la interfaz. Es el limite superior de la resolucion dinamica."},
        {"BRIGHTNESS","El brillo original es 100%."}, {"SATURATION","Cero elimina el color. El original es 100%."},
        {"VOLUME","Ajusta todo el sonido del juego."}, {"BACKGROUND_MUTE","Silencia al cambiar de ventana."},
        {"MUSIC_VOLUME","Ajusta la musica del juego. Los videos tienen su propio volumen."},
        {"VOICE_VOLUME","Ajusta los dialogos. Los sonidos de criaturas se controlan en Efectos."},
        {"EFFECTS_VOLUME","Ajusta acciones, ambiente, criaturas e interfaz."},
        {"GAME_VOLUME","Controla la mezcla de musica, voces y efectos."}, {"MOVIE_VOLUME","Ajusta el audio separado de los videos."},
        {"OUTPUT_DEVICE","Auto sigue al sistema. El dispositivo elegido se usa al reiniciar."},
        {"MENU_BUTTONS","Nintendo confirma con el boton derecho. PlayStation y Xbox usan el inferior. Solo afecta a este menu."},
        {"RUMBLE","Ajusta la intensidad de la vibracion."}, {"CONTROLLER","Selecciona el mando por su numero de conexion."},
        {"LEFT_DEADZONE","Sube este valor si el personaje se mueve al soltar la palanca."},
        {"RIGHT_DEADZONE","Sube este valor si la camara gira al soltar la palanca."},
        {"INVERT_RIGHT_X","Invierte izquierda y derecha en la palanca derecha y sus teclas."},
        {"INVERT_RIGHT_Y","Invierte arriba y abajo en la palanca derecha y sus teclas."},
        {"STICK_SENSITIVITY","Ajusta la respuesta de la palanca derecha."},
        {"MOUSE_CAMERA","Manten el boton derecho del raton para girar la camara."},
        {"MOUSE_SENSITIVITY","Ajusta la respuesta del raton."},
    };
    for (unsigned i = 0; i < sizeof help / sizeof *help; i++)
        if (!strcmp(help[i].key, key + 9)) return help[i].help;
    return fallback;
}
