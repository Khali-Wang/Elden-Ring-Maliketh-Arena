import unreal as u, math,json,traceback
from pathlib import Path
base=Path(u.Paths.convert_relative_path_to_full(u.Paths.project_dir()))
out=base/'Checks'/'Final'
src=base/'FinalSource'
out.mkdir(exist_ok=True)
level=u.get_editor_subsystem(u.LevelEditorSubsystem)
actors=u.get_editor_subsystem(u.EditorActorSubsystem)
ed=u.get_editor_subsystem(u.UnrealEditorSubsystem)
ea=u.EditorAssetLibrary
lib=u.LevelSequenceEditorBlueprintLibrary
cr=u.ControlRigSequencerLibrary
tools=u.AssetToolsHelpers.get_asset_tools()
V=u.Vector
R=u.Rotator
def log(*v):u.log('STAGE '+' '.join(map(str,v)))
def vec(v):return [round(z,5) for z in (v.x,v.y,v.z)]
w=ed.get_editor_world()
theta=math.radians(17.8)
X=V(math.cos(theta),math.sin(theta),0)
Y=V(-X.y,X.x,0)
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
folder='/Game/Cinematic'
def getworld(name):
 global w,aa,a,c
 if ed.get_editor_world().get_name()!=name:assert level.load_level('/Game/Preview/'+name)
 w=ed.get_editor_world()
 aa={o.get_actor_label():o for o in actors.get_all_level_actors()}
 a=aa['Pilgrim']
 c=a.get_component_by_class(u.SkeletalMeshComponent)
getworld('ArenaFinal')
preset=u.load_asset(folder+'/MRQ_Ashen_1080p')
assert preset
queue=u.MoviePipelineQueue()
for start,stop in [(0,1038)]:
 job=queue.allocate_new_job(u.MoviePipelineExecutorJob)
 job.map=u.SoftObjectPath('/Game/Preview/ArenaFinal.ArenaFinal')
 job.sequence=u.SoftObjectPath('/Game/Cinematic/LS_AshenPassage.LS_AshenPassage')
 job.job_name='Validate '+str(start)
 job.set_configuration(preset)
 cfg=job.get_configuration()
 output=cfg.find_or_add_setting_by_class(u.MoviePipelineOutputSetting)
 aa=cfg.find_or_add_setting_by_class(u.MoviePipelineAntiAliasingSetting)
 log('output',output.output_resolution,output.output_directory,output.file_name_format,aa.spatial_sample_count)
 assert output.output_resolution.x==1920 and output.output_resolution.y==1080 and aa.spatial_sample_count==4
 output.output_directory=u.DirectoryPath(str(out/'FullHD'))
 output.file_name_format='Frame_{frame_number}'
 output.override_existing_output=True
 output.use_custom_playback_range=True
 output.custom_start_frame=start
 output.custom_end_frame=stop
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
