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
tag='BufferViewport'
directory=out/'GBuffer'
directory.mkdir(exist_ok=True)
# One camera, plus one simultaneous native buffer dump for each output format.
buffers=['BaseColor','WorldNormal','Roughness','Metallic','Specular','AmbientOcclusion','SceneDepth','ShadingModel','MaterialAO','SceneColor','WorldTangent','FinalImage']
schedule=[(0.,'Lit'),(2.9,'Overview'),(6.9,'BaseColor'),(10.2,'WorldNormal'),(13.7,'Roughness'),(16.6,'Metallic'),(18.9,'Specular'),(21.5,'AmbientOcclusion'),(24.6,'SceneDepth'),(27.9,'ShadingModel'),(30.3,'Overview'),(33.4,'Lit')]
command('r.BufferVisualizationOverviewTargets '+','.join(buffers))
for drake in [aa['Stormwing %02d'%i] for i in [1,2,3]]:
 c=drake.get_component_by_class(u.SkeletalMeshComponent)
 c.set_editor_property('pause_anims',True)
def activate(channel):
 if channel=='Lit':viewmode(lit)
 else:A.set_editor_viewport_visualize_buffer('None' if channel=='Overview' else channel)
 fixed()
 level.editor_invalidate_viewports()
 log('active channel',channel,A.get_editor_active_viewport_view_mode())
def dump(hdr):
 subdir=directory/('EXR' if hdr else 'PNG')
 subdir.mkdir(exist_ok=True)
 dest=subdir/('Hall.exr' if hdr else 'Hall.png')
 command('r.BufferVisualizationOverviewTargets '+','.join(buffers+(['SceneDepthWorldUnits'] if hdr else [])))
 command('r.BufferVisualizationDumpFrames 1')
 command('r.BufferVisualizationDumpFramesAsHDR '+str(int(hdr)))
 task=A.take_high_res_screenshot(2560,1440,str(dest).replace(chr(92),'/'),capture_hdr=hdr)
 log('dump',dest)
 return task
t0=time.perf_counter()
started=None
active=-1
stage=2 if '-HallExtraBuffers' in u.SystemLibrary.get_command_line() else 0
stamp=t0+1.4
task=None
actions=[]
def tick(dt):
 global started,active,stage,stamp,task
 try:
  now=time.perf_counter()
  if stage==0:
   if started is None:
    if now-t0<2.9:return
    started=record(tag)
    return
   assert recorder.poll() is None
   t=now-started
   j=max(i for i,s in enumerate(schedule) if t>=s[0])
   if j!=active:
    activate(schedule[j][1]);active=j
    actions.append([schedule[j][1],round(t,4)])
   if t<36.45:return
   stop()
   (out/'Channels.json').write_text(json.dumps(dict(map=path,camera=[[-4190,0,372],[3850,0,1390]],switches=actions,buffers=buffers),indent=2))
   stage=1;stamp=now
  elif now-stamp>1.6:
   stamp=now+600. # Screenshot preparation may re-enter a Slate tick.
   if stage==1:task=dump(False)
   elif stage==2:task=dump(True)
   elif stage==3:
    command('r.BufferVisualizationDumpFrames 0')
    command('r.BufferVisualizationDumpFramesAsHDR 0')
    command('r.BufferVisualizationOverviewTargets '+','.join(buffers))
    activate('Overview')
   elif stage==4:
    task=A.take_high_res_screenshot(2560,1440,(directory/'Overview.png').as_posix())
   else:
    log('native outputs',[p.name for p in directory.rglob('*')])
    finish();return
   stamp=time.perf_counter()+1.2;stage+=1
 except:
  u.log_error(traceback.format_exc());finish()
start(tick)
