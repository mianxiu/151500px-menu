import copy
import json
import math
import random
import unittest

from backend.arrangement import plan, Spine, measure_step


def source(i=1,x=0,y=0,color=None,**props):
    base=dict(id=i,x=x,y=y,width=20,height=10,opacity=100,rgb=color)
    return {**base,**props}


class ArrangementTests(unittest.TestCase):
    def test_key_shape_reserves_a_slot_on_cubic_and_splits_the_blend(self):
        params=dict(mode='blend',count=4,morph=True,fit=True,group_sources=True,
                    path=[[0,0],[100,0]],handles=[[[0,100],[100,100]]])
        curve=Spine(params['path'],params['handles'])
        layers=[source(),source(3,*curve.at(.4)),source(2,100)]
        rows=plan(layers,params,[0,.4,1])
        self.assertEqual([(r['source'],r['end']) for r in rows],[(1,3),(3,2),(3,2)])
        for row,t in zip(rows,[.2,.6,.8]):
            x,y=curve.at(t)
            self.assertAlmostEqual(row['x'],x)
            self.assertAlmostEqual(row['y'],y)
        self.assertEqual(len(plan(layers,{**params,'count':8},[0,.4,1])),7)
        self.assertEqual(len(plan([layers[0],layers[2]],params)),4)
        with self.assertRaises(ValueError):
            plan(layers,{**params,'count':1},[0,.4,1])

    def test_keys_in_multiple_spans_keep_original_endpoints(self):
        params=dict(mode='blend',count=3,morph=True,fit=True,group_sources=True)
        layers=[source(i+1,x) for i,x in enumerate([0,25,100,150,200])]
        rows=plan(layers,params,[0,.25,1,1.5,2])
        self.assertEqual([r['source'] for r in rows],[2,2,3,4])
        self.assertEqual([round(r['x']) for r in rows],[50,75,125,175])

    def test_cubic_spine_uses_arc_length_and_true_tangents(self):
        path=[[0,0],[100,0]]
        handles=[[[0,100],[100,100]]]
        curve=Spine(path,handles)
        self.assertAlmostEqual(curve.length,200,places=6)
        self.assertAlmostEqual(curve.at(.5)[1],75,places=6)
        self.assertAlmostEqual(curve.tangent_angle(.5),0,places=5)
        self.assertAlmostEqual(curve.tangent_angle(1),-90,places=5)
        straight=Spine(path,[[[0,0],[0,0]]])
        self.assertAlmostEqual(straight.at(.5)[0],50,places=5)
        args=dict(mode='blend',path=path,handles=handles,count=3,orient=True,group_sources=True)
        rows=plan([source(),source(2,100)],args)
        self.assertEqual(len(rows),3)
        self.assertAlmostEqual(rows[1]['angle'],-90,places=5)
        for bad in [None,[],[[1,2]],[[[0,0],[0,math.nan]]],handles*2]:
            with self.assertRaises(ValueError):
                plan([source(),source(2,100)],dict(args,handles=bad))
        for bad in [dict(smart_object=True),dict(morph=True,fit=True,include_sources=True)]:
            with self.assertRaises(ValueError):
                plan([source(),source(2,100)],dict(args,**bad))

    def test_pins_are_cyclic_unique_and_scoped_to_fitted_pairs(self):
        params=dict(mode='blend',count=1,morph=True,fit=True,rotate_handles=True)
        layers=[source(),source(2,60),source(3,120)]
        ok=[[0,0,0,800000],[0,0,200000,0],[0,0,500000,300000],[1,0,0,0]]
        self.assertEqual(len(plan(layers,dict(params,pins=ok))),2)
        for pins in [None, [], ok*9, ok+[[0,0,0,400000]], ok+[[0,0,20,100000]],
                     ok+[[0,0,600000,100000]], [[2,0,0,0]], [[0,0,1,1000000]],
                     [[0,0,True,1]], [[0,0,1]], [[-1,0,0,1]]]:
            with self.assertRaises(ValueError):
                plan(layers,dict(params,pins=pins))
        with self.assertRaises(ValueError):
            plan(layers,dict(params,fit=False,pins=ok))

    def test_fitted_chain_includes_each_source_exactly_once(self):
        layers=[source(7),source(3,60,10),source(9,140,50)]
        params=dict(mode='blend',count=2,morph=True,fit=True,include_sources=True,smart_object=True)
        rows=plan(layers,params)
        self.assertEqual([r['source'] for r in rows],[7,7,7,3,3,3,9])
        self.assertEqual([r['source'] for r in rows if r.get('original')],[7,3,9])
        self.assertEqual([r.get('end') for r in rows],[None,3,3,None,9,9,None])
        self.assertEqual(len(plan(layers,dict(params,include_sources=False))),4)
        self.assertEqual(len(plan(layers[:2],dict(params,count=126))),128)
        for patch in (dict(count=127),dict(fit=False),dict(morph=False),dict(include_sources=1),
                      dict(smart_object='false'),dict(fit='true')):
            with self.assertRaises(ValueError):
                plan(layers[:2],dict(params,**patch))

    def test_measure_and_continue_pair_using_only_second_source(self):
        pair=[source(7,10,40,[255,0,0],opacity=80),
              source(4,20,55,[0,0,255],width=30,height=8,opacity=65)]
        step=measure_step(pair)
        self.assertEqual(step,dict(step=[10,15],scale=150,scale_y=80,opacity=-15,hue=-120))
        result=plan(pair,dict(mode='repeat',count=2,rotate=30,**step))
        for i,item in enumerate(result,1):
            self.assertEqual(item['source'],4)
            self.assertEqual((item['x'],item['y']),(20+10*i,55+15*i))
            self.assertAlmostEqual(item['width'],30*1.5**i)
            self.assertAlmostEqual(item['height'],8*.8**i)
            self.assertEqual(item['angle'],30*i)
            self.assertEqual(item['opacity'],65-15*i)
        self.assertEqual(result[0]['rgb'],[0,255,0])
        self.assertEqual(result[1]['rgb'],[255,0,0])
        self.assertEqual(measure_step(pair[::-1])['hue'],120)

    def test_repeat_step_limits_and_no_hue_on_grey(self):
        pair=[source(3,color=[44,44,44]),source(4,color=[200,0,0])]
        self.assertEqual(measure_step(pair)['hue'],0)
        self.assertIsNone(measure_step(pair[:1]))
        self.assertIsNone(measure_step([source(),source(2,width=400)]))
        self.assertIsNone(measure_step([source(x=-300000),source(2,x=300000)]))
        for patch in [dict(count=129),dict(scale_y=0),dict(scale_y=True),dict(scale_y=math.nan),
                      dict(scale_y=1000,count=7),dict(morph=True),dict(spacing=9),dict(path=[[0,0],[5,5]])]:
            with self.subTest(patch=patch),self.assertRaises(ValueError):
                plan(pair,dict(mode='repeat',count=1)|patch)
        for invalid in [pair[:1],pair+[source(5)]]:
            with self.assertRaises(ValueError):
                plan(invalid,dict(mode='repeat',count=1))

    def test_exact_copy_budget_and_adjacent_segments(self):
        layers=[source(i, i*10, 0) for i in range(1,17)]
        items=plan(layers,dict(mode='blend',count=8,morph=True))
        self.assertEqual(len(items),120)
        for k,item in enumerate(items):
            self.assertEqual((item['source'],item['end']), (k//8+1,k//8+2))
            self.assertAlmostEqual(item['fraction'],(k%8+1)/9)
        self.assertEqual(len(plan(layers[:9],dict(mode='blend',count=16))),128)
        for excessive in (layers+[source(17)], layers):
            with self.assertRaises(ValueError):
                plan(excessive,dict(mode='blend',count=9 if len(excessive)==16 else 1))

    def test_spacing_roundoff_and_document_boundaries(self):
        # At the very end of the path a blend must exclude the other original.
        end=.1+.2
        params=dict(count=128,path=[[0,0],[0,0],[end,0]],spacing=.1)
        line=plan([source()],dict(mode='path',**params))
        self.assertEqual(len(line),3)
        self.assertAlmostEqual(line[-1]['x'],end)
        blend=plan([source(),source(2,end,0)],dict(mode='blend',**params))
        self.assertEqual(len(blend),2)
        self.assertTrue(all(0<item['x']<end for item in blend))
        for sign in (-1,1):
            p=dict(mode='line',count=1,step=[sign,0])
            self.assertEqual(plan([source(x=sign*299999)],p)[0]['x'],sign*300000)
            with self.assertRaises(ValueError):
                plan([source(x=sign*300000)],p)

    def test_seeded_preview_survives_json_roundtrip_without_mutating_sources(self):
        rng=random.Random(7382)
        for iteration in range(500):
            mode=('line','grid','radial','path','blend')[iteration%5]
            with self.subTest(mode=mode,iteration=iteration):
                count=rng.randint(1,128)
                layers=[source(1,100,-100,[0,255,127],opacity=0)]
                params=dict(mode=mode,count=count,columns=rng.randint(1,128),
                            sweep=rng.choice([-360,360,-.001,.001,180]),step=[-1.5,1.5],
                            rotate=rng.uniform(-360,360),opacity=rng.choice([-100,0,100]),
                            scale=rng.choice([99,100,101]),seed=rng.randint(0,2**31-1),
                            jitter=rng.choice([0,.25,10000]),hue=rng.choice([-360,0,360]))
                if mode=='blend':
                    layers.append(source(2,-100,100,[255,0,255],opacity=100))
                    params['morph']=bool(iteration%2)
                if mode=='path' or mode=='blend' and iteration%2:
                    params['path']=[[100,-100],[0,0],[0,0],[-100,100]]
                before=copy.deepcopy((layers,params))
                items=plan(layers,params)
                self.assertEqual((layers,params),before)
                self.assertEqual(items,plan(*json.loads(json.dumps(before))))
                self.assertEqual(len(items),count)
                json.dumps(items,allow_nan=False)
                for item in items:
                    self.assertTrue(0<=item['opacity']<=100)
                    self.assertTrue(-180<=item['angle']<180)
                    self.assertTrue(all(0<=channel<=255 for channel in item['rgb']))

    def test_line_and_grid_exclude_the_original(self):
        for mode in ('line','grid'):
            items=plan([source()],dict(mode=mode,count=5,columns=3,step=[-30,8]))
            self.assertEqual(len(items),5)
            self.assertEqual([(item['x'],item['y']) for item in items],
                [(-30*i,8*i) for i in range(1,6)] if mode=='line' else
                [(-30,0),(-60,0),(0,8),(-30,8),(-60,8)])

    def test_full_circle_has_no_duplicate_and_partial_includes_last(self):
        for sweep in (-360,360,90,-90):
            items=plan([source(x=10)],dict(mode='radial',count=3,sweep=sweep))
            self.assertEqual(len({(round(x['x'],3),round(x['y'],3)) for x in items}),3)
            for item in items:
                self.assertAlmostEqual(math.hypot(item['x'],item['y']),10)
                self.assertGreater(math.dist((item['x'],item['y']),(10,0)),1)
            last_angle=math.radians(sweep*(.75 if abs(sweep)==360 else 1))
            self.assertAlmostEqual(items[-1]['y'],10*math.sin(last_angle))

    def test_arc_length_and_repeated_nodes(self):
        path=[[0,0],[0,0],[30,0],[30,0],[30,70]]
        self.assertEqual(Spine(path).at(1),(30,70))
        items=plan([source()],dict(mode='path',count=3,path=path,spacing=20))
        self.assertEqual([(it['x'],it['y']) for it in items],[(20,0),(30,10),(30,30),(30,50),(30,70)])
        blend=plan([source(),source(2,30,70)],dict(mode='blend',count=2,path=path,spacing=20))
        self.assertEqual(len(blend),4)
        self.assertEqual(blend[-1]['y'],50)
        with self.assertRaises(ValueError):
            plan([source(),source(2,50,100)],dict(mode='blend',count=2,path=path))

    def test_multisource_transition_is_piecewise_and_preserves_ends(self):
        layers=[source(color=[0,0,0]),source(2,100,200,[255,255,255],height=20,opacity=0),
                source(3,300,300,[255,0,0])]
        items=plan(layers,dict(mode='blend',count=1,perceptual=False,rotate=-45))
        self.assertEqual([(it['x'],it['y'],it['opacity']) for it in items],[(50,100,50),(200,250,50)])
        self.assertEqual([it['source'] for it in items],[1,2])
        self.assertEqual(items[0]['rgb'],[127.5]*3)
        self.assertEqual(items[1]['rgb'],[255,127.5,127.5])
        self.assertEqual(items[0]['height'],15)
        self.assertEqual(items[0]['angle'],-22.5)
        self.assertEqual(layers[0],source(color=[0,0,0]))
        lab=plan(layers,dict(mode='blend',count=1))
        self.assertEqual([round(c) for c in lab[0]['rgb']],[99]*3)

    def test_deterministic_noise_color_opacity_rotation_and_scale(self):
        params=dict(mode='line',count=3,step=[25,0],scale=120,hue=120,
                    opacity=-55,rotate=140,jitter=10,seed=937)
        layers=[source(color=[255,0,0])]
        items=plan(layers,params)
        self.assertEqual(items,plan(layers,params))
        self.assertEqual(items[:2],plan(layers,dict(params,count=2)))
        self.assertNotEqual(items,plan(layers,dict(params,seed=0)))
        self.assertEqual(items[0]['rgb'],[0,255,0])
        self.assertEqual([it['opacity'] for it in items],[45,0,0])
        self.assertEqual([it['angle'] for it in items],[140,-80,60])
        self.assertAlmostEqual(items[1]['width'],28.8)
        self.assertLessEqual(abs(items[2]['x']-75),10)

    def test_morph_uses_adjacent_sources_and_excludes_both_endpoints(self):
        layers=[source(2),source(4,100,0),source(7,300,0)]
        result=plan(layers,dict(mode='blend',count=1,morph=True,spacing=50))
        self.assertEqual([(r['source'],r['end'],r['fraction']) for r in result],
                         [(2,4,.5),(4,7,.25),(4,7,.5),(4,7,.75)])
        for params in [dict(mode='line',count=3,morph=True),dict(mode='line',count=2,morph=1)]:
            with self.assertRaises(ValueError):
                plan([source()],params)

    def test_grid_stagger_and_radial_path_orient(self):
        staggered=plan([source(x=10,y=20)],dict(mode='grid',count=3,columns=2,step=[40,30],stagger=.5))
        # k=1 -> row 0 col 1 (50,20); k=2 -> row 1 col 0 shifted +20 (30,50); k=3 -> row 1 col 1 shifted +20 (70,50)
        self.assertEqual([(round(r['x']),round(r['y'])) for r in staggered],[(50,20),(30,50),(70,50)])
        oriented_radial=plan([source(x=100,y=0)],dict(mode='radial',count=3,center=[0,0],sweep=360,orient=True))
        self.assertEqual([round(r['angle']) for r in oriented_radial],[90,-180,-90])
        oriented_path=plan([source(x=0,y=0)],dict(mode='path',count=4,path=[[0,0],[100,0],[100,100]],orient=True))
        # t=0.25 on horizontal segment (0 deg), t=0.75 and 1.0 on vertical segment (+90 deg)
        self.assertAlmostEqual(oriented_path[0]['angle'],0)
        self.assertAlmostEqual(oriented_path[2]['angle'],90)
        self.assertAlmostEqual(oriented_path[3]['angle'],90)
        for bad in (dict(stagger=3),dict(orient=1),dict(gap_mode='yes'),dict(rows=0)):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                plan([source()],{**dict(mode='grid',count=2,columns=2,step=[10,10]),**bad})

    def test_reject_invalid_sources_and_bounds_before_writes(self):
        for update in (dict(count=True),dict(count=129),dict(count=0),
                       dict(seed=-1),dict(rotate=float('nan')),dict(scale=float('inf')),
                       dict(step=[0,300000]),dict(step=[[],0]),dict(scale=1000,count=32),
                       dict(mode='path',path=[[1,1],[1,1]]),dict(mode='radial'),
                       dict(mode='path',path=[[0,0],[1000,0]],spacing=.1),
                       dict(perceptual=1),dict(unrecognized=1),dict(hue=30)):
            with self.subTest(update=update), self.assertRaises(ValueError):
                plan([source()],{**dict(mode='line',count=2),**update})
        for layers in ([],[source(),source()],[source(),source(2,color=[0,0,0])],
                       [source(),source(2),source(3)],[source(),source(2,width=0)]):
            with self.subTest(layers=layers),self.assertRaises(ValueError):
                plan(layers,dict(mode='blend',count=65))


class ArrangementSessionTests(unittest.IsolatedAsyncioTestCase):
    async def test_pins_need_matching_guides_and_fresh_plan(self):
        self.target.update(layer_ids=[1,2])
        self.observed.update(layers=[source(),source(2,60,10)],vector_sources=True,
                             fit_preview=[[[[0,0,0,0],[0,1,1,1],[1,0,1,0]]]])
        args=dict(revision='rev',params=dict(mode='blend',count=2,morph=True,fit=True,pins=[[0,0,0,1000]]))
        await self.tool.read({},self.guard)
        with self.assertRaises(ValueError):
            await self.tool.dispatch('arrange.plan',args,self.guard)
        side=[[0,0,0,0,0,0,0],[500000,1,1,1,1,1,1]]
        self.observed.update(fit_guides=[[[side,side]]])
        await self.tool.read({},self.guard)
        await self.tool.dispatch('arrange.plan',args,self.guard)
        args['params']['pins'][0][-1]=3000
        with self.assertRaises(ValueError):
            await self.tool.dispatch('arrange.apply',args,self.guard)
        self.app.bridge.execute_arrangement.assert_not_called()
        await self.tool.dispatch('arrange.plan',args,self.guard)
        await self.tool.dispatch('arrange.apply',args,self.guard)
        payload=self.app.bridge.execute_arrangement.await_args.args[1]
        self.assertEqual(payload['params']['pins'],[[0,0,0,3000]])
        self.assertNotIn('fit_guides',payload)
        side[1][0]=0
        with self.assertRaises(ValueError):
            await self.tool.read({},self.guard)

    async def test_fitted_preview_gates_output_and_uses_exact_source_ids(self):
        self.target.update(layer_ids=[1,2])
        self.observed.update(layers=[source(),source(2,60,10)],vector_sources=True)
        args=dict(revision='rev',params=dict(mode='blend',count=3,morph=True,fit=True,include_sources=True))
        await self.tool.read({},self.guard)
        with self.assertRaises(ValueError):
            await self.tool.dispatch('arrange.plan',args,self.guard)
        self.observed.update(fit_preview=[[[[0,0,0,0],[0,1,1,1],[1,0,1,0]]]],smart_output=True)
        await self.tool.read({},self.guard)
        self.assertEqual(len((await self.tool.dispatch('arrange.plan',args,self.guard))['items']),5)
        args['params']['smart_object']=True
        with self.assertRaises(ValueError):
            await self.tool.dispatch('arrange.apply',args,self.guard)
        await self.tool.dispatch('arrange.plan',args,self.guard)
        result=await self.tool.dispatch('arrange.apply',args,self.guard)
        self.assertIn('智能对象',result['message'])
        payload=self.app.bridge.execute_arrangement.await_args.args[1]
        self.assertTrue(payload['params']['fit'] and payload['params']['include_sources'] and payload['params']['smart_object'])
        self.assertNotIn('fit_preview',payload)
        self.observed['fit_preview'][0][0][0][0]=math.inf
        with self.assertRaises(ValueError):
            await self.tool.read({},self.guard)

    def setUp(self):
        from unittest.mock import AsyncMock, Mock
        from backend.arrangement import Arrangement
        self.app=Mock()
        self.tool=Arrangement(self.app)
        self.guard=AsyncMock()
        self.target=dict(session='s',document_id=1,active_layer_id=1,layer_ids=[1])
        self.observed=dict(target=self.target,layers=[source()],revision='rev')
        self.app.bridge.transport.call.return_value=dict(session='s',arrangement=self.observed)
        self.app.bridge.execute_arrangement=AsyncMock(return_value={'task_id':'tx'})
        self.args=dict(revision='rev',params=dict(mode='line',count=2,step=[9,5]))

    async def test_read_preview_apply_once_with_immutable_source(self):
        data=await self.tool.dispatch('arrange.read',{},self.guard)
        data['layers'][0]['x']=888
        preview=await self.tool.dispatch('arrange.plan',self.args,self.guard)
        self.assertEqual(preview['items'][0]['x'],9)
        preview['items'][0]['x']=666
        result=await self.tool.dispatch('arrange.apply',self.args,self.guard)
        self.assertEqual(result['task_id'],'tx')
        call=self.app.bridge.execute_arrangement.await_args
        self.assertEqual(call.args[0],self.target)
        self.assertEqual(call.args[1]['items'][0]['x'],9)
        self.assertIs(call.kwargs['before_dispatch'],self.guard)
        with self.assertRaises(ValueError):
            await self.tool.dispatch('arrange.apply',self.args,self.guard)
        self.app.bridge.execute_arrangement.assert_awaited_once()

    async def test_compact_command_round_trips_with_preview_defaults(self):
        await self.tool.read({},self.guard)
        self.args['params'].update(path=[],scale=110)
        preview=await self.tool.dispatch('arrange.plan',self.args,self.guard)
        await self.tool.dispatch('arrange.apply',self.args,self.guard)
        payload=self.app.bridge.execute_arrangement.await_args.args[1]
        self.assertNotIn('path',payload['params'])
        self.assertEqual(self.args['params']['path'],[])
        self.target.update(active_layer_id=9,layer_ids=[9])
        self.observed['saved']=payload['params']
        data=await self.tool.read({},self.guard)
        self.assertEqual(plan(data['layers'],data['saved']),preview['items'])

    async def test_pair_step_and_multi_point_reopen(self):
        self.target.update(active_layer_id=2,layer_ids=[1,2])
        self.observed['layers']=[source(1),source(2,63,9,height=20)]
        data=await self.tool.read({},self.guard)
        self.assertEqual(data['increment']['scale_y'],200)
        params=dict(mode='repeat',count=1,columns=2,center=[0,0],jitter=0,seed=1,
                    sweep=360,rotate=0,spacing=0,perceptual=True,**data['increment'])
        args=dict(revision=data['revision'],params=params)
        reply=await self.tool.dispatch('arrange.plan',args,self.guard)
        self.assertEqual(reply['items'][0]['source'],2)
        self.assertEqual(reply['items'][0]['height'],40)
        await self.tool.dispatch('arrange.apply',args,self.guard)
        self.target.update(active_layer_id=3,layer_ids=[3])
        for mode,points in [('repeat',None),('blend',[[0,0],[63,9]]),
                            ('blend',[[k,k/7] for k in range(64)])]:
            self.observed['saved']=dict(params,mode=mode)
            if points:self.observed['saved']['path']=points
            saved=await self.tool.read({},self.guard)
            self.assertEqual(saved['saved'],self.observed['saved'])
        self.observed['saved']['path'].append([63,9])
        with self.assertRaises(ValueError):
            await self.tool.read({},self.guard)
        self.assertIsNone(self.tool.snapshot)

    async def test_fail_closed_on_bad_saved_parameters_and_wrong_session(self):
        self.observed['saved']=dict(mode='line',count=1)
        self.target.update(active_layer_id=2,layer_ids=[2])
        with self.assertRaises(ValueError):
            await self.tool.read({},self.guard)
        params=dict(mode='line',count=2,columns=1,step=[12,0],center=[0,0],jitter=0,seed=1,
                    scale=100,sweep=360,opacity=0,hue=0,rotate=0,spacing=0,perceptual=True)
        self.observed['saved']=params
        self.assertEqual((await self.tool.read({},self.guard))['saved'],params)
        for key,bad in [('path',[]),('seed',True),('columns',0),('jitter',float('inf'))]:
            self.observed['saved']={**params,key:bad}
            with self.assertRaises(ValueError):
                await self.tool.read({},self.guard)
            self.assertIsNone(self.tool.snapshot)
        self.observed['saved']=params
        self.target['session']='s2'
        with self.assertRaises(ValueError):
            await self.tool.read({},self.guard)

    async def test_obsolete_and_failed_plans_do_not_authorize_writes(self):
        await self.tool.read({},self.guard)
        for op,stale in [('arrange.apply',dict(revision='other')),
                         ('arrange.plan',dict(params={'mode':'line','count':129})),
                         ('arrange.apply',dict(params=dict(mode='line',count=1)))]:
            await self.tool.dispatch('arrange.plan',self.args,self.guard)
            with self.assertRaises(ValueError):
                await self.tool.dispatch(op,{**self.args,**stale},self.guard)
            with self.assertRaises(ValueError):
                await self.tool.dispatch('arrange.apply',self.args,self.guard)
        self.app.bridge.execute_arrangement.assert_not_awaited()

    async def test_replace_group_when_reopening_existing_arrangement(self):
        self.target.update(active_layer_id=9,layer_ids=[9])
        self.observed['edit_group_id']=9
        self.observed['saved']=dict(mode='grid',count=3,columns=2,rows=2,step=[40,30],center=[0,0],
                                    sweep=360,scale=100,rotate=0,opacity=0,hue=0,jitter=0,seed=0,
                                    spacing=0,perceptual=True,stagger=.5,gap_mode=True)
        data=await self.tool.dispatch('arrange.read',{},self.guard)
        self.assertEqual(data['edit_group_id'],9)
        plan_args=dict(revision='rev',params=dict(mode='grid',count=3,columns=2,rows=2,step=[40,30],stagger=.5,gap_mode=True))
        await self.tool.dispatch('arrange.plan',plan_args,self.guard)
        apply_args=dict(revision='rev',params={**plan_args['params'],'replace_group':True})
        res=await self.tool.dispatch('arrange.apply',apply_args,self.guard)
        self.assertIn('已更新',res['message'])
        payload=self.app.bridge.execute_arrangement.await_args.args[1]
        self.assertTrue(payload.get('replace_group'))
        self.assertNotIn('replace_group',payload['params'])
        self.assertEqual(payload['params']['stagger'],.5)
        self.assertTrue(payload['params']['gap_mode'])

    async def test_unknown_write_never_retried_or_reused(self):
        from backend.uxp_bridge import UxpResultUnknown
        await self.tool.read({},self.guard)
        await self.tool.dispatch('arrange.plan',self.args,self.guard)
        self.app.bridge.execute_arrangement.side_effect=UxpResultUnknown('missing receipt')
        with self.assertRaises(UxpResultUnknown):
            await self.tool.dispatch('arrange.apply',self.args,self.guard)
        with self.assertRaises(ValueError):
            await self.tool.dispatch('arrange.apply',self.args,self.guard)
        self.app.bridge.execute_arrangement.assert_awaited_once()
