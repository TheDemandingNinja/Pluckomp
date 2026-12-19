// Spanish text for the host's panels (menu.c) and the PC Settings button's label (game_settings.c), which follow the
// game's language (ov_language), in Spanish for es and es-419 and in English otherwise. The panel font is ASCII, so the Spanish has no
// accents. Profile keys, input names and screenshot names stay as they are; a missing string falls back to English.
#pragma once
#include <string.h>
#include "ov.h"

static inline int menu_spanish(void) { return !strncmp(ov_language(), "es", 2); }

static inline const char *menu_label(const char *name) {
    if (!menu_spanish()) return name;
    static const struct { const char *en, *es; } labels[] = {
        {"Resume", "Continuar"}, {"Quit game", "Salir del juego"}, {"PC Settings", "Ajustes del PC"},
        {"Settings: Options > PC Settings", "Ajustes: Opciones > Ajustes del PC"},
        {"Restart to apply", "Reinicia para aplicar"},
        {"Display", "Pantalla"}, {"Graphics", "Graficos"}, {"Audio", "Audio"}, {"Controls", "Controles"},
        {"Map controls", "Asignar botones"},
        {"Console mode", "Modo de consola"}, {"Text language", "Idioma del texto"},
        {"Run in background", "Jugar en segundo plano"}, {"Gamepad in background", "Mando en segundo plano"},
        {"FPS overlay", "Mostrar FPS"}, {"Window mode", "Modo de ventana"}, {"Game aspect", "Formato del juego"},
        {"Picture fit", "Ajuste de imagen"}, {"Window size", "Resolucion"}, {"Frame limit", "Limite de FPS"},
        {"VSync", "Sincronizacion vertical"}, {"Dynamic resolution", "Resolucion dinamica"},
        {"Upscaler", "Reescalado"}, {"FSR sharpness", "Nitidez FSR"},
        {"Anisotropic filtering", "Filtro anisotropico"}, {"3D render scale", "Escala 3D"},
        {"Brightness", "Brillo"}, {"Saturation", "Saturacion"}, {"Master volume", "Volumen general"},
        {"Mute in background", "Silencio al salir"}, {"Game mix", "Audio del juego"}, {"Music", "Musica"},
        {"Voices", "Voces"}, {"Effects", "Efectos"}, {"Movie mix", "Audio de videos"},
        {"Output device", "Salida de audio"}, {"Rumble", "Vibracion"},
        {"Left stick dead zone", "Zona muerta izquierda"}, {"Right stick dead zone", "Zona muerta derecha"},
        {"Invert right stick X", "Invertir eje X derecho"}, {"Invert right stick Y", "Invertir eje Y derecho"},
        {"Controller", "Mando activo"}, {"Right stick speed", "Velocidad palanca der."},
        {"Mouse camera", "Camara con raton"}, {"Mouse sensitivity", "Sensibilidad del raton"},
        {"Restore defaults", "Restablecer valores"}, {"Reset all bindings", "Restablecer botones"},
        {"Keyboard", "Teclado"}, {"Gamepad", "Mando"}, {"Apply", "Aplicar"}, {"Back", "Volver"},
        {"Confirm", "Confirmar"}, {"Tab", "Pestana"}, {"Discard", "Descartar"}, {"Keep editing", "Seguir editando"},
        {"Apply your changes?", "Aplicar los cambios?"}, {"Could not apply", "No se pudo aplicar"},
        {"OK", "Aceptar"}, {"Keep", "Conservar"}, {"Revert", "Deshacer"}, {"Clear", "Borrar"},
        {"Keep display settings?", "Conservar los ajustes de pantalla?"},
        {"Open", "Abrir"}, {"On", "Si"}, {"Off", "No"}, {"Muted", "Silencio"}, {"Auto", "Auto"},
        {"Windowed", "Ventana"}, {"Borderless", "Sin bordes"}, {"Fullscreen", "Pantalla completa"},
        {"Fit", "Ajustar"}, {"Stretch", "Estirar"}, {"Fast", "Rapida"}, {"Unlimited", "Sin limite"},
        {"Handheld", "Portatil"}, {"Docked", "Base"}, {"Low", "Baja"}, {"Normal", "Normal"}, {"Strong", "Fuerte"},
        {"Window", "Ventana"}, {"Game", "Juego"},
    };
    for (unsigned i = 0; i < sizeof labels / sizeof *labels; i++)
        if (!strcmp(labels[i].en, name)) return labels[i].es;
    return name;
}

static inline const char *menu_help(const char *key, const char *fallback) {
    if (!menu_spanish()) return fallback;
    static const struct { const char *key, *help; } help[] = {
        {"OPERATION_MODE", "Si el juego funciona como en una consola en base o portatil. Se aplica al reiniciar."},
        {"LANG", "Idioma del texto del juego. Auto usa el idioma del sistema. Se aplica al reiniciar."},
        {"ASSUME_FOCUS", "Desactivado pausa el juego y las cargas hasta que vuelvas a la ventana."},
        {"BACKGROUND_INPUT", "Permite usar el mando en segundo plano. El teclado solo funciona en la ventana activa."},
        {"FPS_OVERLAY", "Muestra los FPS y el tiempo medio de cada fotograma."},
        {"WINDOW_MODE", "Sin bordes usa el escritorio. Pantalla completa usa la resolucion mas cercana. F11 alterna. "
                        "Confirmas el modo nuevo en 15 segundos."},
        {"GAME_ASPECT", "Los formatos anchos muestran mas a los lados. Se aplica al reiniciar."},
        {"ASPECT", "Ajustar conserva las proporciones. Estirar llena la pantalla."},
        {"WINDOW_SIZE", "Tamano de la ventana o resolucion de pantalla completa. Confirmas el cambio en 15 segundos."},
        {"FPS_LIMIT", "Pantalla sigue la frecuencia del monitor hasta 240 FPS. Otros limites se escriben en "
                      "settings.ini o en el lanzador. Mas de 30 FPS es experimental y puede causar fallos."},
        {"VK_PRESENT", "Rapida descarta cuadros sobrantes. Activada espera al monitor. Desactivada puede causar cortes "
                       "en la imagen."},
        {"DYNAMIC_RES", "Reduce la resolucion 3D si la GPU no alcanza los FPS elegidos."},
        {"UPSCALER", "FSR 3.1 y DLSS son experimentales. DLSS requiere una RTX y la biblioteca de NVIDIA. Si fallan "
                     "se usa FSR 1."},
        {"FSR_SHARPNESS", "Ajusta la nitidez de FSR. Cero desactiva el filtro."},
        {"ANISO", "Mejora las texturas vistas en angulo. Se aplica al reiniciar."},
        {"SCENE_SCALE", "Ajusta la resolucion 3D sin cambiar la interfaz. Es el limite superior de la resolucion "
                        "dinamica."},
        {"BRIGHTNESS", "El brillo original es 100%."}, {"SATURATION", "Cero elimina el color. El original es 100%."},
        {"VOLUME", "Ajusta todo el sonido del juego."}, {"BACKGROUND_MUTE", "Silencia al cambiar de ventana."},
        {"MUSIC_VOLUME", "Ajusta la musica del juego. Los videos tienen su propio volumen."},
        {"VOICE_VOLUME", "Ajusta los dialogos. Los sonidos de criaturas se controlan en Efectos."},
        {"EFFECTS_VOLUME", "Ajusta acciones, ambiente, criaturas e interfaz."},
        {"GAME_VOLUME", "Controla la mezcla de musica, voces y efectos."},
        {"MOVIE_VOLUME", "Ajusta el audio separado de los videos."},
        {"OUTPUT_DEVICE", "Auto sigue al sistema. El dispositivo elegido se usa al reiniciar."},
        {"RUMBLE", "Ajusta la intensidad de la vibracion."},
        {"CONTROLLER", "Selecciona el mando por su numero de conexion."},
        {"LEFT_DEADZONE", "Sube este valor si el personaje se mueve al soltar la palanca."},
        {"RIGHT_DEADZONE", "Sube este valor si la camara gira al soltar la palanca."},
        {"INVERT_RIGHT_X", "Invierte izquierda y derecha en la palanca derecha y sus teclas."},
        {"INVERT_RIGHT_Y", "Invierte arriba y abajo en la palanca derecha y sus teclas."},
        {"STICK_SENSITIVITY", "Ajusta la respuesta de la palanca derecha."},
        {"MOUSE_CAMERA", "Manten el boton derecho del raton para girar la camara."},
        {"MOUSE_SENSITIVITY", "Ajusta la respuesta del raton."},
    };
    for (unsigned i = 0; i < sizeof help / sizeof *help; i++)
        if (!strcmp(help[i].key, key + 9)) return help[i].help;
    return fallback;
}
