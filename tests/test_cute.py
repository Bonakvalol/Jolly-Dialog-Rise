from pathlib import Path
import subprocess as sp, tempfile, itertools, re, sys, zipfile
base=Path(sys.argv[1]) if len(sys.argv)>1 else Path(r'D:\workspace\Jolly8')
old=Path('Jollik-Swim-Bow.zip')
names='good_boy sit_down lie_down stretch walk dance wave scratch swim bow love disco_L disco_R'.split()
calls=['anim_'+n+'()' for n in names[:-2]]+['anim_disco_step(false)','anim_disco_step(true)']
neutral=(90,90,90,90)
def trace(src,header):
 with tempfile.TemporaryDirectory() as td:
  out=Path(td)
  for n in ['driver/ledc.h','esp_err.h','esp_log.h','freertos/FreeRTOS.h','freertos/task.h']:
   f=out/n
   f.parent.mkdir(exist_ok=True)
   f.write_text('')
  (out/'servo.h').write_bytes(header)
  (out/'servo.c').write_bytes(src)
  code=r'''
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
typedef unsigned TickType_t;
typedef int ledc_channel_t;
typedef struct {int speed_mode,duty_resolution,timer_num,freq_hz,clk_cfg;} ledc_timer_config_t;
typedef struct {int gpio_num,channel,speed_mode,timer_sel,intr_type,duty,hpoint;} ledc_channel_config_t;
enum { LEDC_CHANNEL_0, LEDC_CHANNEL_1, LEDC_CHANNEL_2, LEDC_CHANNEL_3, LEDC_LOW_SPEED_MODE, LEDC_TIMER_14_BIT, LEDC_TIMER_0, LEDC_AUTO_CLK, LEDC_INTR_DISABLE };
#define ESP_ERROR_CHECK(x) assert((x)==0)
#define ESP_OK 0
#define ESP_FAIL 1
#define ESP_LOGI(...)
#define ledc_timer_config(t) 0
#define ledc_channel_config(t) 0
#define ledc_update_duty(m,ch) 0
static int pwm[4]={1228,1228,1228,1228};
static int ledc_set_duty(int mode,int ch,int value){assert(ch>=0 && ch<4);pwm[ch]=value;return 0;}
#define ledc_get_duty(m,ch) pwm[ch]
static unsigned now;
#define xTaskGetTickCount() now
#define pdMS_TO_TICKS(t) ((t)/10)
static void record_step(unsigned dt);
#define vTaskDelay(dt) record_step(dt)
#define vTaskDelayUntil(p,dt) do {unsigned inc=(dt);assert(inc>0);*(p)+=inc; record_step(inc);}while(0)
#include "servo.c"
static void record_step(unsigned dt) {
    assert(dt>0);
    printf("%u %u %d %d %d %d %d %d %d %d\n",10*now,10*dt,cur.fl,cur.fr,cur.bl,cur.br,pwm[0],pwm[1],pwm[2],pwm[3]);
    now+=dt;
}
int main(void){
'''
  for name,call in zip(names,calls):
   code+=f'now=0; puts("@{name}"); {call}; assert(servo_neutral_pwm());\n'
  (out/'test.c').write_text(code+'return 0;}\n')
  sp.run(['cmd.exe','/d','/c',r'call D:\VS\Common7\Tools\VsDevCmd.bat -no_logo -arch=amd64 && cl /nologo /std:c11 /utf-8 /O2 test.c /Fe:test.exe >build.log'],cwd=out,check=False)
  if not (out/'test.exe').exists():raise RuntimeError((out/'build.log').read_text(encoding='utf8',errors='replace')[:800])
  raw=sp.check_output([str(out/'test.exe')],cwd=out,timeout=10).decode()
  return {x.splitlines()[0]:[tuple(map(int,l.split())) for l in x.splitlines()[1:]] for x in raw.split('@')[1:]}
def duty(deg):
 return ((500+deg*2000//180)*16383)//20000
def stats(rows):
 prev=neutral
 peak=0
 for t,dt,a,b,c,d,*pwms in rows:
  p=(a,b,c,d)
  assert min(p)>=90-fold and max(p)<=90+fold and dt>=20
  assert [duty(x) for x in (a,180-b,180-c,d)]==pwms
  peak=max(peak,max(abs(x-y) for x,y in zip(prev,p)))
  prev=p
 assert prev==neutral and peak
 return sum(r[1] for r in rows),min(min(r[2:6]) for r in rows),max(max(r[2:6]) for r in rows),peak

h=(base/'main/servo.h').read_bytes()
fold=int(re.search(rb'#define FLOOR_FOLD +([0-9]+)',h)[1])
seat=int(re.search(rb'#define SIT_REAR_DEG +([0-9]+)',h)[1])
s=(base/'main/main.c').read_text(encoding='utf8')
assert 45<fold<=60 and seat==126
if old.exists():
 with zipfile.ZipFile(old) as z:
  before=trace(z.read('source/main/servo.c'),z.read('source/main/servo.h'))
  oldmain=z.read('source/main/main.c').decode().replace('\r\n','\n')
  for left,right in [('#define JOLLY_LED','static SemaphoreHandle_t'),('        bool busy =','        if (cooldown || wake)')]:
   assert s.split(left)[1].split(right)[0]==oldmain.split(left)[1].split(right)[0]
  assert z.read('source/sdkconfig')==(base/'sdkconfig').read_bytes()
else:before=None
names.extend(['cute','hello','show_scratch'])
calls.extend(['anim_cute()','anim_hello()','anim_show_scratch()'])
after=trace((base/'main/servo.c').read_bytes(),h)
assert list(after)==names
if before:
 for n in ('good_boy','stretch','walk','dance','bow','disco_L','disco_R'):
  assert before[n]==after[n],n
 assert after['cute']==before['swim']
 assert after['hello']==before['wave']
 assert after['show_scratch']==before['scratch']
 print('Exact frame matches: bow, good boy, stretch, walk, dance, disco L/R, cute = old swim, greeting and standing scratch. LED unchanged.')
print('name           ms   min  max  biggest change/step (deg)')
for n,r in after.items():
 ms,lo,hi,peak=stats(r)
 print(f'{n:13} {ms:5} {lo:4} {hi:4} {peak:3}')
 assert peak<=3 and all(row[1]%20==0 for row in r)
 if n not in ('lie_down','swim'):assert 45<=lo<=hi<=135
 if n in ('lie_down','swim','sit_down','wave','scratch'):
  for row in r:
   assert all(670<=q<=1785 for q in row[6:])
for a,b in itertools.product(after,repeat=2):
 assert after[a][-1][2:6]==neutral
 assert max(abs(x-y) for x,y in zip(after[a][-1][2:6],after[b][0][2:6]))<=3
for order in itertools.permutations(('hello','bow','show_scratch','stretch','good_boy'),4):
 assert all(after[n][-1][2:6]==neutral for n in order)
print('16 motion paths, all 256 boundary pairs, 120 four-trick sequences: neutral outputs.')
def poses(n):return [r[2:6] for r in after[n]]
sit=poses('sit_down')
rest=(90,90,seat,seat)
start=sit.index(rest)
tail=next(i for i,row in enumerate(after['sit_down']) if row[1]==1600)+1
assert all(a==b==90 and c==d for a,b,c,d in sit)
assert all(a[2]<=b[2] for a,b in zip(sit[:start],sit[1:start+1]))
assert all(a[2]>=b[2] for a,b in zip(sit[tail:],sit[tail+1:]))
assert stats(after['sit_down'])[3]==1
for n in ('wave','scratch'):
 p=poses(n)
 assert p[:start+1]==sit[:start+1]
 assert p[-len(sit[tail:]):]==sit[tail:]
 assert after[n][-len(sit[tail:])-1][1]>=500
 mid=p[start:len(p)-len(sit[tail:])]
 if n=='wave':
  assert all(b==90 and c==d==seat for a,b,c,d in mid)
  assert max(a for a,b,c,d in mid)==132
 else:
  assert all(a==b==90 and c==seat and 122<=d<=135 for a,b,c,d in mid)
  assert sum(a[3]<135 and b[3]==135 for a,b in zip(mid,mid[1:]))==5
print('Seated paw and scratch: common entry/exit, support restored before rising. Five rear strokes.')
l=poses('lie_down')
assert (90+fold,90+fold,90-fold,90-fold) in l
assert all(a==b and c==d and a+c==180 for a,b,c,d in l)
assert stats(after['lie_down'])[3]==1
for name,depth,amp in [('swim',fold,12),('cute',45,15)]:
 r=after[name]; i=next(i for i,row in enumerate(r) if row[1]==400)
 j=next(i for i,row in enumerate(r) if row[1]==300)
 kicks=poses(name)[i:j+1]
 assert kicks[0]==kicks[-1]==(90-depth,)*4
 assert all(a==d and b==c and min(a,b)==90-depth and max(a,b)<=90-depth+amp for a,b,c,d in kicks)
 for k in range(4):assert sum(a[k]==90-depth and b[k]>90-depth for a,b in zip(kicks,kicks[1:]))==6
 assert all(len(set(row[2:6]))==1 for row in r[:i]+r[j:])
print('Both swimming routines: six alternating cycles. Lower swim and lie use the extra range only during floor poses.')
parts=[]
for a,b,c,d in poses('love'):
 assert a+b==c+d==180 and (a==90 or c==90)
 part='front' if a!=90 else 'rear' if c!=90 else ''
 if part and (not parts or part!=parts[-1]):parts.append(part)
assert parts==['front','rear','front']
assert 'handle_command(afe, CMD_HELLO)' in s
assert 'CMD_CUTE' in s and 'anim_cute}' in s
print('Love: front, rear, front. This is a simulation of PWM commands, not a sensor measurement.')

