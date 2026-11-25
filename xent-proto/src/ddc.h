#ifndef LUMA_DDC_H
#define LUMA_DDC_H

#include <windows.h>

#define LUMA_MAXMON 8

typedef struct LumaMon
{
	int    n;
	char   name [LUMA_MAXMON][128];
	float  bright[LUMA_MAXMON];   /* 0..100 */
	DWORD  maxv [LUMA_MAXMON];
	HANDLE h    [LUMA_MAXMON];
	/* ui / 设置状态 */
	int    page;
	int    light;
	int    autostart;
	int    pos;
	/* 快捷键：en/mods/vk/ok */
	int    hk_en [3];
	int    hk_mods[3];
	int    hk_vk [3];
	int    hk_ok [3];
	int    capture_i;             /* 正在录入的快捷键序号，-1 无 */
} LumaMon;

void luma_ddc_init(LumaMon *m);
void luma_ddc_set(LumaMon *m, int idx, float pct);

#endif
