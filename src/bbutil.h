/*
 * Copyright (c) 2011-2015 BlackBerry Limited.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef _UTILITY_H_INCLUDED
#define _UTILITY_H_INCLUDED

#include <EGL/egl.h>
#include <screen/screen.h>
#include <sys/platform.h>

extern EGLDisplay egl_disp;
extern EGLSurface egl_surf;

typedef struct font_t font_t;

#define BBUTIL_DEFAULT_FONT "/usr/fonts/font_repository/monotype/arial.ttf"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Attaches bbutil text rendering to an EGL display/surface that was created by
 * another renderer. This avoids creating a second Screen window.
 */
void bbutil_use_existing_egl(EGLDisplay display, EGLSurface surface);

/**
 * Loads the font from the specified font file.
 * NOTE: requires bbutil_use_existing_egl() to have attached a valid EGL surface
 * @param font_file string indicating the absolute path of the font file
 * @param point_size used for glyph generation
 * @param dpi used for glyph generation
 * @return pointer to font_t structure on success or NULL on failure
 */
font_t* bbutil_load_font(const char* font_file, int point_size, int dpi);

/**
 * Destroys the passed font
 * @param font to be destroyed
 */
void bbutil_destroy_font(font_t* font);

/**
 * Renders the specified message using current font starting from the specified
 * bottom left coordinates.
 * NOTE: requires bbutil_use_existing_egl() to have attached a valid EGL surface

 *
 * @param font to use for rendering
 * @param msg the message to display
 * @param x, y position of the bottom-left corner of text string in world coordinate space
 * @param rgba color for the text to render with
 */
void bbutil_render_text(font_t* font, const char* msg, float x, float y, float r, float g, float b, float a);

/**
 * Returns the non-scaled width and height of a string
 * NOTE: requires bbutil_use_existing_egl() to have attached a valid EGL surface

 *
 * @param font to use for measurement of a string size
 * @param msg the message to get the size of
 * @param return pointer for width of a string
 * @param return pointer for height of a string
 */
void bbutil_measure_text(font_t* font, const  char* msg, float* width, float* height);

#ifdef __cplusplus
}
#endif

#endif
