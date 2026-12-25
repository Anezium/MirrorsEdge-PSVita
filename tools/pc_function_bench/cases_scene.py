"""Faith's own body in a scene: the slots of her animation tree."""
from bench import Case, F
from pcfn import Stub
from cases_anim import cast

CHILD = 'Engine.AnimNodeBlendBase.AnimBlendChild'
CASES = []


def case(*a, **k):
    CASES.append(Case(*a, **k))


# One row of weights, for the slots that have its name. A slot has four children here and two in her tree.
SLOTS = {'slot1': 4, 'slot2': 2}
case('scene_weights', 0x12B9FD0, 0x12BA050, 'src/core/animtree.cpp:6867', {'self': 'TdPlayerPawn', **{s: 'TdAnimNodeSlot' for s in SLOTS}},
     [*[F(f'channels+{4 * k}', 'f', -.5, 1.5, edges=[0, 1]) for k in range(3)], F('rows+0', 'i', choices=[7]), F('rows+4', 'i', choices=[0, 1]),
      *[f for s in SLOTS for f in (F(f'{s}.NodeName+0', 'i', choices=[7, 7, 7, 8]), F(f'{s}.NodeName+4', 'i', choices=[0, 1]))],
      *[F(f'{s}.Children[{k}].Weight', 'f', 0, 1) for s, n in SLOTS.items() for k in range(n)]],
     [(f'{s}.Children[{k}].Weight', 'f') for s, n in SLOTS.items() for k in range(n)],
     title='ATdPlayerPawn::MAT_SetAnimWeights, with UAnimNodeSlot::MAT_SetAnimWeights', args=['&infos'], blocks={'infos': 12, 'rows': 0x14, 'channels': 12},
     lists={'infos': ('rows', 1), 'rows+8': ('channels', 3)}, refs={'self.SlotNodes[0]': 'slot1', 'self.SlotNodes[1]': 'slot2'},
     arrays={'self.SlotNodes': 2, **{f'{s}.Children': n for s, n in SLOTS.items()}}, elements={f'{s}.Children': CHILD for s in SLOTS}, code=[(0xCEFC10, 0xCEFE6B)],
     note='the names are compared by the host program here, and by MeMatineeCast::pose_player in the game')

# The place of a clip that a scene holds. The PC finds the clip by its name in the sets of the mesh, the last set first.
CLIPS, SETS = [f'clip{n}' for n in range(4)], ['set0', 'set1']


def called(key, few=(5, 6, 7)):
    return [F(f'{key}+0', 'i', choices=list(few)), F(f'{key}+4', 'i', choices=[0, 0, 1])]


FOUND = dict(outer={c: SETS[n // 2] for n, c in enumerate(CLIPS)}, refs={'seq.SkelComponent': 'mesh', **{f'mesh.AnimSets[{n}]': s for n, s in enumerate(SETS)}, **{f'{s}.Sequences[{k}]': CLIPS[2 * n + k] for n, s in enumerate(SETS) for k in range(2)}},
             arrays={'mesh.AnimSets': 2, **{f'{s}.Sequences': 2 for s in SETS}})
HOLDS = {'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn', 'body': 'SkeletalMesh', 'seq': 'AnimNodeSequence', **{s: 'AnimSet' for s in SETS}, **{c: 'AnimSequence' for c in CLIPS}}
NAMED = [*called('name', (0, 5, 5, 6, 6, 7)), *[f for c in CLIPS for f in (*called(f'{c}.SequenceName'), F(f'{c}.SequenceLength', 'f', .1, 5, far=False))],
         F('mesh.SkeletalMesh', 'r:body', choices=[1, 1, 1, 0]), F('seq.AnimSeqName+0', 'i', choices=[0, 5, 6, 7]), F('seq.AnimSeqName+4', 'i', choices=[0, 0, 1]), F('seq.AnimSeq', 'r:clip0', choices=[0]),
         F('seq.AnimLinkupIndex', 'i', choices=[0xFFFFFFFF, 0]), F('seq.bIsIssuingNotifies', 'b', choices=[0, 0, 0, 1])]
FIND = [(0xD04450, 0xD044F9), (0xD19FE0, 0xD1A03A), (0xD082E0, 0xD0832D), (0xD08250, 0xD08254)]
LINKUP = {0xD0B470: Stub('the list of the bones of the clip', 1, lambda m, this, args: 0)}
KEPT = {'seq.CachedBoneAtoms+4': 'the pose of the last frame, ours keeps none in the node'}
NOW = [('seq.AnimSeqName+0', 'i'), ('seq.AnimSeqName+4', 'i'), ('seq.AnimLinkupIndex', 'i'), ('seq.AnimSeq', 'r:clip0')]


def then_the_scene(m):
    """The first call gave it the clip of its own name. Now the scene writes another one in the slot."""
    v = m.log['values']
    m.run(m.objects['self'], [v[k] for k in ('channel', 'name+0', 'name+4', 'place', 'fire', 'loops')], None, 0xCF30F0)


case('set_anim', 0xD04450, 0xD044F9, 'src/core/animtree.cpp:AnimTreeRuntime::set_anim', HOLDS, NAMED, NOW, title='UAnimNodeSequence::SetAnim with USkeletalMeshComponent::FindAnimSequence', this='seq',
     args=['name+0', 'name+4'], host_args=[], blocks={'name': 8}, code=FIND[1:], stubs=LINKUP, ignored=KEPT, **FOUND)
case('scene_slot', 0xD04450, 0xD044F9, 'src/core/animtree.cpp:AnimTreeRuntime::scene_clip', {'self': 'AnimNodeSlot', **HOLDS},
     [*NAMED, F('channel', 'i', choices=[0, 0, 0, 1]), F('place', 'f', -.5, 6, edges=[0]), F('loops', 'i', choices=[0, 1]), F('fire', 'i', choices=[0]), F('seq.bPlaying', 'b'), F('seq.bLooping', 'b'),
      F('seq.CurrentTime', 'f', 0, 5), F('seq.PreviousTime', 'f', 0, 5), F('self.Children[0].Anim', 'r:seq', choices=[0]), F('self.Children[1].Anim', 'r:seq', choices=[1])],
     [*NOW, ('seq.bPlaying', 'b'), ('seq.bLooping', 'b'), ('seq.CurrentTime', 'f'), ('seq.PreviousTime', 'f')], title='UAnimNodeSlot::MAT_SetAnimPosition (00cf30f0) after SetAnim, with SetPosition',
     this='seq', args=['seq.AnimSeqName+0', 'seq.AnimSeqName+4'], host_args=[], blocks={'name': 8}, after=then_the_scene, code=[*FIND[1:], (0xCF30F0, 0xCF3178), (0xD04500, 0xD045C4)], elements={'self.Children': CHILD},
     stubs={**LINKUP, 0xCF0580: cast()}, ignored=KEPT, refs=FOUND['refs'], outer=FOUND['outer'], arrays={**FOUND['arrays'], 'self.Children': 2},
     note='the events of the clip are called by MeMatineeCast::play_events in the game')

# A clip of a move in a slot with two channels: which channel takes it, what goes on when the same clip is asked again.
PAIR = ['seq', 'next']
case('play_in_slot', 0xCF67A0, 0xCF6958, 'src/core/animtree.cpp:AnimTreeRuntime::play_custom_anim', {'self': 'TdAnimNodeSlot', **HOLDS, 'seq': 'TdAnimNodeSequence', 'next': 'TdAnimNodeSequence'},
     [*[f for f in NAMED if not f.key.startswith('seq.')], F('rate', 'f', -2, 2, edges=[0., 1.]), F('in', 'f', 0, 1, edges=[0., .2]), F('out', 'f', 0, 1, edges=[0., .2]), F('loop', 'i', choices=[0, 0, 1]), F('over', 'i', choices=[0, 0, 1]),
      F('self.CustomChildIndex', 'i', choices=[0xFFFFFFFF, 0, 1, 1, 2, 2]), F('self.TargetChildIndex', 'i', 0, 2, far=False), F('self.BlendTimeToGo', 'f', 0, 1), F('self.PendingBlendOutTime', 'f', -1, 1), F('self.bIsPlayingCustomAnim', 'b'),
      *[F(f'self.Children[{n}].Weight', 'f', 0, 1, edges=[0., 1e-6, .5, 1.], far=False) for n in range(3)], *[F(f'self.TargetWeight[{n}]', 'f', 0, 1, far=False) for n in range(3)],
      F('self.Children[0].Anim', 'i', choices=[0]), *[F(f'self.Children[{n + 1}].Anim', f'r:{s}', choices=[1]) for n, s in enumerate(PAIR)], F('mesh.GlobalAnimRateScale', 'f', .5, 2),
      *[F(f'{c}.RateScale', 'f', .5, 2) for c in CLIPS],
      *[f for s in PAIR for f in (F(f'{s}.AnimSeqName+0', 'i', choices=[0, 5, 5, 6, 7]), F(f'{s}.AnimSeqName+4', 'i', choices=[0, 0, 0, 1]), F(f'{s}.AnimSeq', 'r:clip0', choices=[0]), F(f'{s}.AnimLinkupIndex', 'i', choices=[0xFFFFFFFF, 0]),
        F(f'{s}.bIsIssuingNotifies', 'b', choices=[0, 0, 0, 1]), F(f'{s}.bPlaying', 'b'), F(f'{s}.bLooping', 'b'), F(f'{s}.bLoopingWithNotify', 'b', choices=[0, 0, 1]), F(f'{s}.bCauseActorAnimEnd', 'b'), F(f'{s}.bCauseActorAnimPlay', 'b', choices=[0]),
        F(f'{s}.bForceRefposeWhenNotPlaying', 'b', choices=[0]), F(f'{s}.CurrentTime', 'f', 0, 5), F(f'{s}.PreviousTime', 'f', 0, 5), F(f'{s}.Rate', 'f', -2, 2), F(f'{s}.SynchGroupName+0', 'i', choices=[0]), F(f'{s}.SynchGroupName+4', 'i', choices=[0]))]],
     [('ret', 'f'), ('self.CustomChildIndex', 'i'), ('self.TargetChildIndex', 'i'), ('self.BlendTimeToGo', 'f'), ('self.PendingBlendOutTime', 'f'), ('self.bIsPlayingCustomAnim', 'b'),
      *[(f'self.Children[{n}].Weight', 'f') for n in range(3)], *[(f'self.TargetWeight[{n}]', 'f') for n in range(3)],
      *[(f'{s}.{k}', t) for s in PAIR for k, t in (('AnimSeqName+0', 'i'), ('AnimSeqName+4', 'i'), ('AnimLinkupIndex', 'i'), ('AnimSeq', 'r:clip0'), ('bPlaying', 'b'), ('bLooping', 'b'), ('bCauseActorAnimEnd', 'b'), ('CurrentTime', 'f'), ('PreviousTime', 'f'), ('Rate', 'f'))]],
     ret='f', title='UAnimNodeSlot::PlayCustomAnim with its search of a channel, SetAnim, PlayAnim, SetActiveChild and GetAnimPlaybackLength', args=['name+0', 'name+4', 'rate', 'in', 'out', 'loop', 'over'], host_args=[], blocks={'name': 8},
     code=[*FIND, (0x41E0B0, 0x41E0D5), (0x415D60, 0x415D85), (0xCEFE70, 0xCEFF76), (0xCEFF80, 0xCF0036), (0xCF31B0, 0xCF3270), (0xD02C10, 0xD02C8C), (0x120DFD0, 0x120E016), (0xD045D0, 0xD04676), (0xD023D0, 0xD02430)],
     stubs={**LINKUP, 0xCF0580: cast(), 0xD05FF0: Stub('nothing', 0, lambda *a: 0), 0xD02660: Stub('nothing', 0, lambda *a: 0)}, scratch={0x1FFCE74: 4}, globals={0x1FFCE74: 0}, classes={'seq': 0x1FFCE74, 'next': 0x1FFCE74}, ignored={**KEPT, 'next.CachedBoneAtoms+4': KEPT['seq.CachedBoneAtoms+4']}, elements={'self.Children': CHILD},
     refs={**FOUND['refs'], 'next.SkelComponent': 'mesh', 'self.SkelComponent': 'mesh'}, outer=FOUND['outer'], arrays={**FOUND['arrays'], 'self.Children': 3, 'self.TargetWeight': 3})

# The weapon of a policeman chooses how the arms aim.
PROFILES = 3
case('aim_profile', 0xCEF790, 0xCEF812, 'src/core/me_player.cpp:set_aim_profile', {'self': 'TdAnimNodeAimOffset', 'model': 'TdAnimNodeAimOffset'},
     [*called('name'), F('self.TemplateNode', 'r:model'), F('self.CurrentProfileIndex', 'i', choices=range(PROFILES)),
      *[f for o in ('self', 'model') for n in range(PROFILES) for f in called(f'{o}.Profiles[{n}].ProfileName')]],
     [('self.CurrentProfileIndex', 'i')], title='UAnimNodeAimOffset::SetActiveProfileByName with SetActiveProfileByIndex', args=['name+0', 'name+4'], host='native:SetActiveProfileByName',
     blocks={'name': 8}, arrays={f'{o}.Profiles': PROFILES for o in ('self', 'model')}, elements={f'{o}.Profiles': 'Engine.AnimNodeAimOffset.AimOffsetProfile' for o in ('self', 'model')},
     code=[(0xCF6330, 0xCF6377)], stubs={0xCF5CF0: Stub('the bones of the profile', 0, lambda *a: 0)}, note='ours binds the bones of the new profile at the next tick, bind_aim')

# A sound of a clip: does it go with the actor or stay at its place.
case('notify_sound', 0xD08330, 0xD08448, 'src/core/audio_runtime.cpp:me_notify_follows', {'self': 'AnimNotify_Sound', 'node': 'AnimNodeSequence', 'mesh': 'TdSkeletalMeshComponent', 'pawn': 'TdBotPawn', 'cue': 'SoundCue', 'sound': 'AudioComponent'},
     [F('self.bFollowActor', 'b'), F('self.BoneName+0', 'i', choices=[0, 0, 5]), F('self.BoneName+4', 'i', choices=[0, 0, 0, 1]), F('mesh.Owner', 'r:pawn', choices=[1]), F('sound.bUseOwnerLocation', 'b', choices=[1]), F('sound.bAutoDestroy', 'b', choices=[1]), F('sound.bAllowSpatialization', 'b', choices=[1]), F('sound.bIsUISound', 'b', choices=[0]),
      *[F(f'mesh.LocalToWorld+{k}', 'f', -9000, 9000) for k in (48, 52, 56)]],
     [('sound.bUseOwnerLocation', 'b')], title='UAnimNotify_Sound::Notify', args=['&node'], host_args=[], refs={'node.SkelComponent': 'mesh', 'self.SoundCue': 'cue'}, words={'mesh.Scene': 0}, blocks={'bone': 12}, readable=['bone'], globals={0x2027FD8: 1},
     stubs={0xB6B550: Stub('the voice of a cue', 0, lambda m, this, args: m.objects['sound']), 0xD1A9D0: Stub('the place of the bone', 4, lambda m, this, args: m.spans_by_label['bone']), 0xB6A240: Stub('it plays', 0, lambda *a: 0)},
     ignored={**{f'sound.Location+{k}': 'the place of the bone or of the mesh, read and not run here' for k in (0, 4, 8)}, 'sound.SubtitlePriority': '10000 on the PC and 1 in ours; no sound of a clip in the campaign shows a subtitle'})
