#include "ddc.h"
#include <physicalmonitorenumerationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static BOOL CALLBACK mon_enum(HMONITOR hm, HDC hdc, LPRECT rc, LPARAM lp)
{
	( void ) hdc;
	( void ) rc;
	LumaMon *m = ( LumaMon * ) lp;

	DWORD n = 0;
	for (int a = 0; a < 5; a++)
	{
		if (GetNumberOfPhysicalMonitorsFromHMONITOR(hm, &n) && n > 0) break;
		n = 0;
		Sleep(120);
	}
	if (n == 0) return TRUE;

	PHYSICAL_MONITOR *arr = ( PHYSICAL_MONITOR * ) calloc(n, sizeof(PHYSICAL_MONITOR));
	if (!arr) return TRUE;

	BOOL got = FALSE;
	for (int a = 0; a < 6; a++)
	{
		got = GetPhysicalMonitorsFromHMONITOR(hm, n, arr);
		if (got && arr[0].hPhysicalMonitor != NULL) break;
		got = FALSE;
		Sleep(120);
	}
	if (!got)
	{
		free(arr);
		return TRUE;
	}

	for (DWORD i = 0; i < n && m->n < LUMA_MAXMON; i++)
	{
		DWORD cur = 0, mx = 0;
		BOOL  ok  = FALSE;
		for (int a = 0; a < 8; a++)
		{
			if (GetVCPFeatureAndVCPFeatureReply(arr[i].hPhysicalMonitor, 0x10, NULL, &cur, &mx) && mx > 0)
			{
				ok = TRUE;
				break;
			}
			Sleep(60);
		}
		int idx = m->n++;
		if (ok)
		{
			m->h[idx]      = arr[i].hPhysicalMonitor;
			m->maxv[idx]   = mx;
			m->bright[idx] = mx ? ( float ) cur * 100.0f / ( float ) mx : 0.0f;
		}
		else
		{
			m->h[idx]      = NULL;
			m->maxv[idx]   = 100;
			m->bright[idx] = 0.0f;
		}
		WideCharToMultiByte(
		  CP_UTF8, 0, arr[i].szPhysicalMonitorDescription, -1, m->name[idx], ( int ) sizeof(m->name[idx]), NULL, NULL
		);
		if (!m->name[idx][0]) snprintf(m->name[idx], sizeof(m->name[idx]), "Display %d", idx + 1);
	}
	/* 句柄保留复用，不 DestroyPhysicalMonitors（避免影响后续读写） */
	return TRUE;
}

void luma_ddc_init(LumaMon *m)
{
	/* 只重置显示器相关字段，保留 UI/设置状态 */
	m->n = 0;
	for (int i = 0; i < LUMA_MAXMON; i++)
	{
		m->name[i][0] = 0;
		m->bright[i]  = 0.0f;
		m->maxv[i]    = 100;
		m->h[i]       = NULL;
	}

	EnumDisplayMonitors(NULL, NULL, mon_enum, ( LPARAM ) m);

	if (m->n == 0)
	{
		m->n         = 1;
		m->bright[0] = 50.0f;
		m->maxv[0]   = 100;
		snprintf(m->name[0], sizeof(m->name[0]), "未检测到显示器");
	}
}

void luma_ddc_set(LumaMon *m, int idx, float pct)
{
	if (idx < 0 || idx >= m->n) return;
	if (pct < 0) pct = 0;
	if (pct > 100) pct = 100;
	m->bright[idx] = pct;
	if (m->h[idx])
	{
		DWORD v = ( DWORD ) (pct * ( float ) m->maxv[idx] / 100.0f);
		SetVCPFeature(m->h[idx], 0x10, v);
	}
}
