from pathlib import Path
import math,json,unreal as u
base=Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
out=base/'Checks'/'Architecture'
out.mkdir(exist_ok=True,parents=True)
src=base/'FinalSource'/'Architecture'
ed=u.get_editor_subsystem(u.UnrealEditorSubsystem)
level=u.get_editor_subsystem(u.LevelEditorSubsystem)
actors=u.get_editor_subsystem(u.EditorActorSubsystem)
ea=u.EditorAssetLibrary
lib=u.LevelSequenceEditorBlueprintLibrary
tools=u.AssetToolsHelpers.get_asset_tools()
V=u.Vector
R=u.Rotator
def log(*args):u.log('STAGE '+' '.join(str(a) for a in args))
folder='/Game/Architecture'
path='/Game/Preview/ArenaArchitecture'
name='LS_HallOfStorms'
fps=24
theta=math.radians(17.8)
X=V(math.cos(theta),math.sin(theta),0)
Y=V(-math.sin(theta),math.cos(theta),0)
Z=V(0,0,1)
C=V(23051.398,944.882,41120)
def P(x,y,z):return C+X*x+Y*y+Z*z
def rel(p):
 v=p-C
 return [round(o,4) for o in (v.dot(X),v.dot(Y),v.z)]
def go(i):
 pos=u.MovieSceneSequencePlaybackParams()
 pos.position_type=u.MovieScenePositionType.FRAME
 pos.frame=u.FrameTime(u.FrameNumber(i))
 lib.set_global_position(pos)
def world():
 w=ed.get_editor_world()
 assert w.get_name()=='ArenaArchitecture'
 return w,{a.get_actor_label():a for a in actors.get_all_level_actors()}
def setp(o,**opts):
 for k,v in opts.items():o.set_editor_property(k,v)
def grade(pp,**opts):
 for k,v in opts.items():setp(pp,**{'override_'+k:True,k:v})
def look(e,t):return u.MathLibrary.find_look_at_rotation(e,t)
def polar(radius,angle,z):
 a=math.radians(angle)
 return (radius*math.cos(a),radius*math.sin(a),z)
import subprocess,time,os,shutil,traceback,ctypes
from ctypes import wintypes
def owned_editor_window():
 # Record only a top-level editor window belonging to this process. Never fall back to the desktop.
 user=ctypes.windll.user32
 candidates=[]
 @ctypes.WINFUNCTYPE(wintypes.BOOL,wintypes.HWND,wintypes.LPARAM)
 def visit(hwnd,param):
  proc=wintypes.DWORD()
  user.GetWindowThreadProcessId(hwnd,ctypes.byref(proc))
  if proc.value==os.getpid() and user.IsWindowVisible(hwnd):
   r=wintypes.RECT()
   user.GetClientRect(hwnd,ctypes.byref(r))
   buf=ctypes.create_unicode_buffer(256)
   user.GetWindowTextW(hwnd,buf,256)
   if r.right>=900 and r.bottom>=500 and ('ArenaPreview' in buf.value or 'Unreal Editor' in buf.value):
    candidates.append((r.right*r.bottom,int(hwnd),r.right,r.bottom,buf.value))
  return True
 user.EnumWindows(visit,0)
 log('editor surfaces',candidates)
 assert candidates,'No editor window available'
 return max(candidates)
def record(tag):
 global recorder,errlog
 _,hwnd,width,height,title=owned_editor_window()
 ff=shutil.which('ffmpeg')
 assert ff
 errlog=open(out/(tag+'.log'),'wb')
 target=out/(tag+'.mp4')
 args=[ff,'-hide_banner','-loglevel','warning','-nostats','-filter_complex',
       'gfxcapture=hwnd=%d:capture_cursor=0:max_framerate=60:width=-2:height=-2:resize_mode=scale_aspect,hwdownload,format=bgra,setpts=PTS-STARTPTS,fps=30,scale=out_color_matrix=bt709:out_range=tv,format=yuv420p[v]'%hwnd,
       '-map','[v]','-an','-c:v','h264_nvenc','-preset','p5','-rc','vbr','-cq','15','-b:v','0','-color_primaries','bt709','-color_trc','bt709','-colorspace','bt709','-movflags','+faststart','-t','75','-y',str(target)]
 recorder=subprocess.Popen(args,stdin=subprocess.PIPE,stdout=subprocess.DEVNULL,stderr=errlog,creationflags=subprocess.CREATE_NO_WINDOW)
 return time.perf_counter()
recorder=None
errlog=None
def stop():
 global recorder,errlog
 if recorder:
  if recorder.poll() is None:
   recorder.stdin.write(b'q\n');recorder.stdin.flush()
   try:recorder.wait(timeout=10.)
   except subprocess.TimeoutExpired:
    recorder.terminate();recorder.wait(timeout=4.)
  log('capture exit',recorder.returncode)
  recorder=None
 if errlog:errlog.close();errlog=None
if ed.get_editor_world().get_name()!='ArenaArchitecture':assert level.load_level(path)
w,aa=world()
A=u.AutomationLibrary
mode=u.ViewModeIndex
log('modes',[k for k in dir(mode) if 'LIT' in k or 'WIRE' in k])
log('methods',[k for k in dir(A) if 'viewport' in k])
lit=next(getattr(mode,k) for k in ['VMI_LIT','LIT'] if hasattr(mode,k))
wire=next(getattr(mode,k) for k in dir(mode) if 'BRUSH' in k and 'WIRE' in k)
pillar=aa['aeg240_400__3d72b7d0eed1']
key=level.get_active_viewport_config_key()
log('viewport',key,ed.get_level_viewport_size())
def command(cmd):u.SystemLibrary.execute_console_command(w,cmd)
def camera(eye,target):
 p=P(*eye);t=P(*target)
 ed.set_level_viewport_camera_info(p,look(p,t))
 level.editor_invalidate_viewports()
def clean(enable):
 level.editor_set_game_view(enable)
def viewmode(index):
 A.set_editor_active_viewport_view_mode(index)
 level.editor_invalidate_viewports()
def fixed():
 camera((-4190,0,372),(3850,0,1390))
actors.set_selected_level_actors([])
clean(True)
viewmode(lit)
fixed()
for c in ['r.ScreenPercentage 100','r.MotionBlurQuality 0','r.Editor.Viewport.ScreenPercentageMode.RealTime 0','t.MaxFPS 60','Editor.AsyncTextureCompilationFinishAll']:command(c)
oldgame=False
def finish():
 try:
  stop()
  pillar.set_is_temporarily_hidden_in_editor(False)
  actors.set_selected_level_actors([])
  viewmode(lit)
  clean(oldgame)
  log('recording completed')
 finally:
  u.unregister_slate_post_tick_callback(handle)
  u.EditorPythonScripting.set_keep_python_script_alive(False)
def start(callback):
 global handle
 u.EditorPythonScripting.set_keep_python_script_alive(True)
 handle=u.register_slate_post_tick_callback(callback)
# Editor viewport demonstration. Only a transient rotation is applied in this editor session.
tag='EditorWalkthrough'
initial=pillar.get_actor_rotation()
def spin(delta):
 pillar.set_actor_rotation(R(roll=initial.roll,pitch=initial.pitch,yaw=initial.yaw+delta),True)
def smooth(t):
 t=max(0.,min(1.,t))
 return t*t*(3.-2.*t)
def lerp(a,b,x):return a+(b-a)*x
def aim(eye,yaw,pitch):
 y=math.radians(yaw);pitch=math.radians(pitch)
 camera(eye,(eye[0]+2200*math.cos(y),eye[1]+2200*math.sin(y),eye[2]+2200*math.tan(pitch)))
def around(az,r,z,goal):
 a=math.radians(az)
 camera((-1190+r*math.cos(a),1485+r*math.sin(a),z),(-1190,1485,goal))
def animate(t):
 if t<6.5:
  x=smooth((t-.95)/5.55)
  a=math.radians(-112.)
  eye=(lerp(-4190,-1190+2160*math.cos(a),x),lerp(0,1485+2160*math.sin(a),x),lerp(372,414,x))
  aim(eye,68*x,lerp(7.216,12.85,x))
 elif t<14.:
  x=smooth((t-7.9)/6.1)
  around(lerp(-112,-64,x),lerp(2160,1550,x),lerp(414,302,x),lerp(907,636,x))
 elif t<20.:
  around(-64,1550,302,636)
  spin(52*(smooth((t-14.6)/1.8)-smooth((t-17.5)/1.75)))
 elif t<26.5:
  x=smooth((t-20.15)/6.35)
  around(lerp(-64,-27,x),lerp(1550,1700,x),lerp(302,670,x),lerp(636,935,x))
 else:
  x=smooth((t-27.2)/6.2)
  a=math.radians(-27.)
  eye=(lerp(-1190+1700*math.cos(a),445,x),lerp(1485+1700*math.sin(a),-380,x),lerp(670,2710,x))
  aim(eye,lerp(153,168,x),lerp(8.86,-27,x))
t0=time.perf_counter()
started=None
done=set()
actions=[]
def once(key,t,at,fn):
 if t>=at and key not in done:
  fn()
  actions.append([key,round(t,3)])
  done.add(key);log('action',key,round(t,3))
def select():
 clean(False);actors.set_selected_level_actors([pillar])
def release():
 actors.set_selected_level_actors([]);clean(True)
def tick(dt):
 global started
 try:
  if started is None:
   if time.perf_counter()-t0<2.8:return
   started=record(tag)
   return
  assert recorder.poll() is None
  t=time.perf_counter()-started
  once('select',t,6.85,select)
  once('spin',t,14.6,lambda:None)
  once('restored',t,19.4,lambda:spin(0))
  once('wireframe',t,20.05,lambda:viewmode(wire))
  once('lit',t,25.88,lambda:viewmode(lit))
  once('deselect',t,27,release)
  animate(t)
  if t>35:
   spin(0.)
   assert abs(pillar.get_actor_rotation().yaw-initial.yaw)<.001
   (out/'Walkthrough.json').write_text(json.dumps(dict(model=pillar.get_actor_label(),initialYaw=initial.yaw,finalYaw=pillar.get_actor_rotation().yaw,actions=actions),indent=2))
   finish()
 except:
  u.log_error(traceback.format_exc())
  spin(0);finish()
start(tick)
