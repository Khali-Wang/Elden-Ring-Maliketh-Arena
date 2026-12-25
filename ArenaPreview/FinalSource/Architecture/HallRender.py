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
import traceback
if ed.get_editor_world().get_name()!='ArenaArchitecture': assert level.load_level(path)
w,aa=world()
seq=u.load_asset(folder+'/'+name)
cuts=json.loads((src/'Cameras.json').read_text())
assert lib.open_level_sequence(seq)
lib.set_lock_camera_cut_to_viewport(False)
lib.refresh_current_level_sequence()
drake=aa['Stormwing 01']
go(0);p0=drake.get_actor_location()
for i,s in enumerate(cuts):
 cam=aa[s['label']]
 for k,fr in enumerate((s['start'],(s['start']+s['end'])//2)):
  go(fr);pp=cam.get_actor_location()
  assert (pp-P(*s['eye'][k])).length()<1,(i,k,rel(pp),s['eye'][k])
  assert (cam.get_actor_forward_vector().dot((P(*s['target'][k])-pp).normal()))>.9999
go(465);log('drake travel',(p0-drake.get_actor_location()).length())
assert (p0-drake.get_actor_location()).length()>1000
go(0)
lib.close_level_sequence()
u.SystemLibrary.execute_console_command(w,'MAP CHECK')
draft='-HallDraft' in u.SystemLibrary.get_command_line()
preset=u.load_asset('/Game/Cinematic/MRQ_Ashen_1080p')
queue=u.MoviePipelineQueue()
job=queue.allocate_new_job(u.MoviePipelineExecutorJob)
job.map=u.SoftObjectPath(path+'.ArenaArchitecture')
job.sequence=u.SoftObjectPath(folder+'/'+name+'.'+name)
job.job_name='Hall of Storms'
job.set_configuration(preset)
cfg=job.get_configuration()
o=cfg.find_or_add_setting_by_class(u.MoviePipelineOutputSetting)
aaSettings=cfg.find_or_add_setting_by_class(u.MoviePipelineAntiAliasingSetting)
o.output_directory=u.DirectoryPath(str(out/('Draft' if draft else 'Frames')))
o.file_name_format='Hall_{frame_number}'
o.zero_pad_frame_numbers=4
o.override_existing_output=True
o.output_resolution=u.IntPoint(800,450) if draft else u.IntPoint(1920,1080)
o.output_frame_step=1
o.use_custom_playback_range=False
aaSettings.spatial_sample_count=1 if draft else 4
aaSettings.temporal_sample_count=1
aaSettings.engine_warm_up_count=12 if draft else 32
aaSettings.render_warm_up_count=3 if draft else 12
log('render',o.output_resolution,o.output_directory)
def finished(executor,success):
 log('MRQ DONE',success)
 u.EditorPythonScripting.set_keep_python_script_alive(False)
def failed(executor,pipeline,fatal,msg):
 log('Pipeline error',fatal,msg)
exe=u.MoviePipelinePIEExecutor()
exe.on_executor_finished_delegate.add_callable_unique(finished)
exe.on_executor_errored_delegate.add_callable_unique(failed)
u.EditorPythonScripting.set_keep_python_script_alive(True)
try:
 exe.execute(queue)
 log('started')
except:
 u.EditorPythonScripting.set_keep_python_script_alive(False)
 raise
