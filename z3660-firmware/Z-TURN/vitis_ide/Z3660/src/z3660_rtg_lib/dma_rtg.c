#include <stdio.h>
#include "gfx.h"
#include "video_library.h"

#include "rtg_log.h"
#include "rtg_hal.h"
#include "rtg_memmap.h"
#include "str_dmaop.h"

#include <inttypes.h>

void update_hw_sprite_pos();

void handle_blitter_dma_op(ZZ_VIDEO_STATE* vs, uint16_t zdata)
{
   struct GFXData *data = (struct GFXData*)rtg_hal_mem_ptr(RTG_OFF_SCRATCH);
   //    if((zdata!=11)&&(zdata!=2)&&(zdata!=5))
   //       printf("OP %d\n",zdata);
      debug_printf("blitter_dma_op 0x%X  %s\n",zdata,dma_op_string[zdata]);

   switch(zdata) {
      case OP_DRAWLINE:
         SWAP16(data->x[0]);      SWAP16(data->x[1]);
         SWAP16(data->y[0]);      SWAP16(data->y[1]);
         SWAP16(data->user[0]);   SWAP16(data->user[1]);

         SWAP16(data->pitch[0]);
         SWAP32(data->offset[0]);

         //           printf("OP 1 %d %" PRIx32 "\n",data->pitch[0],((uint32_t) frameBuf) + data->offset[0]);
         //           printf("     %x %x\n",data->x[0],data->y[0]);
         //           printf("     %x %x\n",data->x[1],data->y[1]);
         //           printf("     %x %x\n",data->user[0],data->user[1]);

         set_fb((uint32_t*) (((uintptr_t) vs->framebuffer) + data->offset[0]),
               data->pitch[0]);

         if (data->user[1] == 0xFFFF && data->mask == 0xFF)
            draw_line_solid(data->x[0], data->y[0], data->x[1], data->y[1],
                  data->user[0], data->rgb[0],
                  data->u8_user[GFXDATA_U8_COLORMODE]);
         else
            draw_line(data->x[0], data->y[0], data->x[1], data->y[1],
                  data->user[0], data->user[1], data->user[2], data->rgb[0], data->rgb[1],
                  data->u8_user[GFXDATA_U8_COLORMODE], data->mask, data->u8_user[GFXDATA_U8_DRAWMODE]);

         break;

      case OP_FILLRECT:
         SWAP16(data->x[0]);      SWAP16(data->x[1]);
         SWAP16(data->y[0]);      SWAP16(data->y[1]);

         SWAP16(data->pitch[0]);
         SWAP32(data->offset[0]);

         debug_printf("x0: %d y0: %d\n",data->x[0],data->y[0]);
         debug_printf("x1: %d y1: %d\n",data->x[1],data->y[1]);
         debug_printf("p0: %d o0: %" PRIx32 "\n",data->pitch[0],data->offset[0]);
         debug_printf("rgb0: %" PRIx32 " mask:%02X\n",data->rgb[0],data->mask);
         set_fb((uint32_t*) (((uintptr_t) vs->framebuffer) + data->offset[0]),
               data->pitch[0]);

         if (data->mask == 0xFF)
            fill_rect_solid(data->x[0], data->y[0], data->x[1], data->y[1],
                  data->rgb[0], data->u8_user[GFXDATA_U8_COLORMODE]);
         else
            fill_rect(data->x[0], data->y[0], data->x[1], data->y[1],
                  data->rgb[0], data->u8_user[GFXDATA_U8_COLORMODE], data->mask);
         break;

      case OP_COPYRECT:
      case OP_COPYRECT_NOMASK:
         SWAP16(data->x[0]);      SWAP16(data->x[1]);      SWAP16(data->x[2]);
         SWAP16(data->y[0]);      SWAP16(data->y[1]);      SWAP16(data->y[2]);

         SWAP16(data->pitch[0]);    SWAP16(data->pitch[1]);
         SWAP32(data->offset[0]);   SWAP32(data->offset[1]);
         debug_printf("x0: %d y0: %d\n",data->x[0],data->y[0]);
         debug_printf("x1: %d y1: %d\n",data->x[1],data->y[1]);
         debug_printf("x2: %d y2: %d\n",data->x[2],data->y[2]);
         debug_printf("p0: %d p1: %d\n",data->pitch[0],data->pitch[1]);
         debug_printf("o0: %" PRIx32 " o1: %" PRIx32 "\n",data->offset[0],data->offset[1]);
         debug_printf("mt: %d\n",data->minterm);
         set_fb((uint32_t*) (((uintptr_t) vs->framebuffer) + data->offset[0]),
               data->pitch[0]);

         switch (zdata) {
         case OP_COPYRECT: // Regular BlitRect
            if (data->mask == 0xFF || (data->mask != 0xFF && data->u8_user[GFXDATA_U8_COLORMODE] != MNTVA_COLOR_8BIT))
               copy_rect_nomask(data->x[0], data->y[0], data->x[1], data->y[1], data->x[2],
                     data->y[2], data->u8_user[GFXDATA_U8_COLORMODE],
                     (uint32_t*) (((uintptr_t) vs->framebuffer) + data->offset[0]),
                     data->pitch[0], MINTERM_SRC);
            else
               copy_rect(data->x[0], data->y[0], data->x[1], data->y[1], data->x[2],
                     data->y[2], data->u8_user[GFXDATA_U8_COLORMODE],
                     (uint32_t*) (((uintptr_t) vs->framebuffer) + data->offset[0]),
                     data->pitch[0], data->mask);
            break;
         case OP_COPYRECT_NOMASK: // BlitRectNoMaskComplete
            copy_rect_nomask(data->x[0], data->y[0], data->x[1], data->y[1], data->x[2],
                  data->y[2], data->u8_user[GFXDATA_U8_COLORMODE],
                  (uint32_t*) (((uintptr_t) vs->framebuffer) + data->offset[1]),
                  data->pitch[1], data->minterm);
            break;
         }
         break;

         case OP_RECT_PATTERN:
         case OP_RECT_TEMPLATE: {
            SWAP16(data->x[0]);      SWAP16(data->x[1]);      SWAP16(data->x[2]);
            SWAP16(data->y[0]);      SWAP16(data->y[1]);      SWAP16(data->y[2]);

            SWAP16(data->pitch[0]);    SWAP16(data->pitch[1]);
            SWAP32(data->offset[0]);   SWAP32(data->offset[1]);
            debug_printf("x0: %d y0: %d\n",data->x[0],data->y[0]);
            debug_printf("x1: %d y1: %d\n",data->x[1],data->y[1]);
            debug_printf("x2: %d y2: %d\n",data->x[2],data->y[2]);
            debug_printf("p0: %d p1: %d\n",data->pitch[0],data->pitch[1]);
            debug_printf("o0: %" PRIx32 " o1: %" PRIx32 "\n",data->offset[0],data->offset[1]);
            debug_printf("rgb0: %" PRIx32 "\n",data->rgb[0]);
            debug_printf("rgb1: %" PRIx32 "\n",data->rgb[1]);

            uint8_t* tmpl_data = (uint8_t*) (((uintptr_t) vs->framebuffer) + data->offset[1]);
            set_fb((uint32_t*) (((uintptr_t) vs->framebuffer) + data->offset[0]),
                  data->pitch[0]);

            uint8_t bpp = 2 * data->u8_user[GFXDATA_U8_COLORMODE];
            if (bpp == 0)
               bpp = 1;
            uint16_t loop_rows = 0;

            if (zdata == OP_RECT_PATTERN) {
               SWAP16(data->user[0]);

               loop_rows = data->user[0];

               if (data->u8_user[7]) {
                  printf("RectPattern:\n");
                  printf("%d, %d - %d, %d\n", data->x[0], data->y[0], data->x[0]+data->x[1], data->y[0]+data->y[1]);
                  printf("M:%.2X R: %d D: %d\n", data->mask, data->user[0], data->u8_user[GFXDATA_U8_DRAWMODE]);
               }

               pattern_fill_rect(data->u8_user[GFXDATA_U8_COLORMODE],
                     data->x[0], data->y[0], data->x[1], data->y[1],
                     data->u8_user[GFXDATA_U8_DRAWMODE], data->mask,
                     data->rgb[0], data->rgb[1], data->x[2], data->y[2],
                     tmpl_data, 16, loop_rows);
            }
            else {
               if (data->u8_user[7]) {
                  //                    printf("RectTemplate:\n");
                  //                    printf("%d, %d - %d, %d\n", data->x[0], data->y[0], data->x[0]+data->x[1], data->y[0]+data->y[1]);
                  //                    printf("M:%.2X R: %d D: %d\n", data->mask, data->user[0], data->u8_user[GFXDATA_U8_DRAWMODE]);
               }

               template_fill_rect(data->u8_user[GFXDATA_U8_COLORMODE], data->x[0],
                     data->y[0], data->x[1], data->y[1], data->u8_user[GFXDATA_U8_DRAWMODE], data->mask,
                     data->rgb[0], data->rgb[1], data->x[2], data->y[2], tmpl_data,
                     data->pitch[1]);
            }

            break;
         }

         case OP_P2C:
         case OP_P2D: {
            SWAP16(data->x[0]);     SWAP16(data->x[1]);     SWAP16(data->x[2]);
                                    SWAP16(data->y[1]);     SWAP16(data->y[2]);

            SWAP16(data->pitch[0]);    SWAP16(data->pitch[1]);
            SWAP32(data->offset[0]);   SWAP32(data->offset[1]);

            SWAP16(data->user[0]);
            SWAP16(data->user[1]);
            debug_printf("x0: %d\n",data->x[0]);
            debug_printf("x1: %d y1: %d\n",data->x[1],data->y[1]);
            debug_printf("x2: %d y2: %d\n",data->x[2],data->y[2]);
            debug_printf("p0: %d p1: %d\n",data->pitch[0],data->pitch[1]);
            debug_printf("o0: %" PRIx32 " o1: %" PRIx32 "\n",data->offset[0],data->offset[1]);
            debug_printf("u0: %d u1: %d\n",data->user[0],data->user[1]);

            uint8_t* bmp_data = (uint8_t*) (((uintptr_t) vs->framebuffer) + data->offset[1]);
            set_fb((uint32_t*) (((uintptr_t) vs->framebuffer) + data->offset[0]),
                  data->pitch[0]);

            if (zdata == OP_P2C) {
               p2c_rect(data->x[0], 0, data->x[1], data->y[1], data->x[2],
                     data->y[2], data->minterm, data->user[1], data->mask,
                     data->user[0], data->pitch[1], bmp_data);
            }
            else {
               p2d_rect(data->x[0], 0, data->x[1], data->y[1], data->x[2],
                     data->y[2], data->minterm, data->user[1], data->mask, data->user[0],
                     data->rgb[0], data->pitch[1], bmp_data, data->u8_user[GFXDATA_U8_COLORMODE]);
            }
            break;
         }

         case OP_INVERTRECT:
            SWAP16(data->x[0]);     SWAP16(data->x[1]);
            SWAP16(data->y[0]);     SWAP16(data->y[1]);

            SWAP16(data->pitch[0]);
            SWAP32(data->offset[0]);

            set_fb((uint32_t*) (((uintptr_t) vs->framebuffer) + data->offset[0]),
                  data->pitch[0]);
            invert_rect(data->x[0], data->y[0], data->x[1], data->y[1],
                  data->mask, data->u8_user[GFXDATA_U8_COLORMODE]);
            break;

         case OP_SPRITE_XY:
            if (!vs->sprite_showing)
               break;
            SWAP16(data->x[0]);     SWAP16(data->y[0]);

            vs->sprite_x_base = (int16_t)data->x[0];
            vs->sprite_y_base = (int16_t)data->y[0];

            update_hw_sprite_pos();
            break;

         case OP_SPRITE_CLUT_BITMAP:
         case OP_SPRITE_BITMAP: {
            SWAP16(data->x[2]);     SWAP16(data->y[2]);
            SWAP16(data->x[0]);     SWAP16(data->x[1]);
            SWAP16(data->y[0]);     SWAP16(data->y[1]);

            SWAP32(data->offset[1]);

            uint8_t* bmp_data;

            if (zdata == OP_SPRITE_BITMAP)
               bmp_data = (uint8_t*) (((uintptr_t) vs->framebuffer) + data->offset[1]);
            else
                bmp_data = (uint8_t*) ((uintptr_t) RTG_ADDR_ADJ + data->offset[1]);
            int double_sprite=data->x[2];
            int hires_sprite=data->y[2];

            clear_hw_sprite();

            vs->sprite_x_offset = (int16_t)data->x[0];
            vs->sprite_y_offset = (int16_t)data->y[0];
            vs->sprite_width  = data->x[1];

            if (zdata == OP_SPRITE_CLUT_BITMAP) {
               vs->sprite_x_offset = -(vs->sprite_x_offset);
               vs->sprite_y_offset = -(vs->sprite_y_offset);
            }
            vs->sprite_height = data->y[1];
//            printf("double_sprite %d\n",double_sprite);
//            printf("hires_sprite %d\n",hires_sprite);
//            printf("Sprite Width %d\n",vs->sprite_width);
//            printf("Sprite Height %d\n",vs->sprite_height);

            if (zdata == OP_SPRITE_BITMAP) {
               update_hw_sprite(bmp_data, double_sprite, hires_sprite);
            }
            else {
               //printf("Making a %dx%d cursor (%i %i)\n", sprite_width, sprite_height, sprite_x_offset, sprite_y_offset);
               update_hw_sprite_clut(bmp_data, data->clut1, vs->sprite_width, vs->sprite_height, data->u8offset, double_sprite, hires_sprite);
            }
            update_hw_sprite_pos();
            break;
         }
         case OP_SPRITE_COLOR: {
               debug_printf("data->u8offset = %d data->rgb[0] = 0x%" PRIx32 "\n", data->u8offset, data->rgb[0]);
            vs->sprite_colors[data->u8offset] = data->rgb[0];
            if (data->u8offset != 0 && vs->sprite_colors[data->u8offset] == 0xff00ff)
               vs->sprite_colors[data->u8offset] = 0xfe00fe;
            break;
         }

         case OP_PAN: {
            /* Swap into locals: the struct lives in memory shared with the guest, so writing the
               swapped values back (which SWAP16/SWAP32 do) leaves it in host order. The next read of
               the same field then returns the swapped value and swapping it again yields the byte
               reversed number - a 1280 wide screen came out as pan_w=5, stride=10. */
            uint32_t pan_off = __builtin_bswap32(data->offset[0]);
            uint16_t pan_x0 = __builtin_bswap16(data->x[0]);
            uint16_t pan_y0 = __builtin_bswap16(data->y[0]);
            uint16_t pan_w = __builtin_bswap16(data->x[1]);

            debug_printf("posx %d posy %d pan_width %d offset 0x%" PRIx32 "\n",(int16_t)pan_x0,(int16_t)pan_y0,pan_w,pan_off);
            vs->sprite_x_offset = (int16_t)pan_x0;
            vs->sprite_y_offset = (int16_t)pan_y0;

            vs->framebuffer_pan_width = pan_w;
            uint8_t framebuffer_color_format = data->u8_user[GFXDATA_U8_COLORMODE];
            vs->framebuffer_pan_offset = pan_off + (((int16_t)pan_x0) << framebuffer_color_format);
            vs->framebuffer_pan_offset += ((int16_t)pan_y0) * (vs->framebuffer_pan_width << framebuffer_color_format);
            break;
         }

         case OP_SET_SPLIT_POS:
            SWAP16(data->y[0]);
            SWAP32(data->offset[0]);
               debug_printf("pos = %d offset 0x%" PRIx32 "\n",data->y[0],data->offset[0]);

            vs->bgbuf_offset = data->offset[0];
            vs->split_request_pos = data->y[0];
            break;
        case OP_SET_PALETTE: {
            SWAP16(data->user[0]);
            SWAP16(data->user[1]);
            uint16_t start = data->user[0];
            uint16_t count = data->user[1];
            uint16_t op = data->u8_user[0] ? 19 : 3;

            if (count > 256) count = 256;

            for (uint16_t i = 0; i < count; i++) {
                uint32_t idx = (start + i) & 0xFF;
                uint32_t r = data->clut1[i * 3];
                uint32_t g = data->clut1[i * 3 + 1];
                uint32_t b = data->clut1[i * 3 + 2];
                uint32_t xrgb = (idx << 24) | (r << 16) | (g << 8) | b;
                video_formatter_write(xrgb, op);
            }
            break;
        }
         default:
            break;
   }
}
