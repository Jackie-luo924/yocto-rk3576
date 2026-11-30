/*
 * audio_io.h - 上行监听 / 下行发送
 */
#ifndef VA_AUDIO_IO_H
#define VA_AUDIO_IO_H

struct va_agent;

int  va_audio_start(struct va_agent *a);
void va_audio_stop(struct va_agent *a);

#endif /* VA_AUDIO_IO_H */
