#ifndef LUMA_OSD_H
#define LUMA_OSD_H

#include "ddc.h"

/* 在当前线程（需已有消息循环）创建 OSD 窗口并绑定模型。返回后即可调用 osd_show/osd_nudge。 */
void osd_start(LumaMon *m);
void osd_show(void);
void osd_nudge(int delta);
void osd_hide(void);

#endif
