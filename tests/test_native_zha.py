"""Native ZHA entity discovery and real C request validation, without a local quirk."""
import ctypes
import json
import math
from pathlib import Path
import re
import struct
import subprocess
from unittest.mock import AsyncMock, MagicMock
import pytest
import zigpy.device
import zigpy.types as t
from zigpy.zcl import foundation
from zigpy.zdo.types import NodeDescriptor
from zha.zigbee.device import Device
ROOT = Path(__file__).parents[1]
SPEC = json.loads((ROOT / "integration/native/endpoint-map.json").read_text())
class Op(ctypes.Structure):
    _fields_ = [("kind",ctypes.c_int),("value",ctypes.c_uint32)]
@pytest.fixture(scope="session")
def native():
    # Use the real C decoder through ctypes while HA/Zigpy handle entity creation
    # and ZCL frames. The simulated gateway needs neither a quirk nor a radio.
    dll=ROOT/'build-tests/native-protocol.dll'
    subprocess.run([str(ROOT/'.test-tools/ziglang/zig.exe'),'cc','-shared','-std=c11','-O2','-I'+str(ROOT/'src'),
        str(ROOT/'src/zigbee/native_protocol.c'),'-o',str(dll)],check=True)
    lib=ctypes.CDLL(str(dll))
    lib.gl_native_write.argtypes=[ctypes.c_uint,ctypes.c_uint,ctypes.c_void_p,ctypes.c_size_t,ctypes.POINTER(Op)]
    lib.gl_native_write.restype=ctypes.c_uint8
    lib.gl_native_metadata_scope.argtypes=[ctypes.c_uint,ctypes.c_uint,ctypes.c_void_p,ctypes.c_size_t]
    lib.gl_native_metadata_scope.restype=ctypes.c_int
    return lib
class Firmware:
    def __init__(self,native):
        self.lib=native;self.values={};self.calls=[];self.fail=False;self.replay_metadata=True;self.fail_metadata_reads=False;self.bootstrap_calls=[]
    def bootstrap(self, endpoints=(1,2), split=False, clusters=(13,)):
        self.bootstrap_calls.append((tuple(endpoints),tuple(clusters)))
        for ep in endpoints:
            for cid in clusters:
                if (ep,cid) not in self.values:continue
                cluster=self.raw.endpoints[ep].in_clusters[cid]
                names=(('min_present_value','max_present_value','resolution','present_value','engineering_units','description','application_type') if cid==13
                       else (('description','engineering_units','resolution','present_value') if cid==12
                             else ('description','present_value')))
                reports=[]
                for name in names:
                    a=cluster.find_attribute(name)
                    reports.append(foundation.Attribute(attrid=a.id,value=foundation.TypeValue(type=a.zcl_type,value=a.type(self.values[(ep,cid)][name]))))
                schema=foundation.GENERAL_COMMANDS[foundation.GeneralCommand.Report_Attributes].schema
                header=foundation.ZCLHeader.general(19,foundation.GeneralCommand.Report_Attributes,direction=foundation.Direction.Server_to_Client)
                assert header.frame_control.disable_default_response
                for batch in ([reports] if not split else [[r] for r in reports]):
                    packet=header.serialize()+schema(attribute_reports=batch).serialize()
                    assert len(packet)<82
                    h,args=cluster.deserialize(packet)
                    try:
                        cluster.handle_message(h,args)
                    except AttributeError:
                        if not split:raise


    def report(self,ep,cluster,name,value):
        self.values[(ep,cluster)][name]=value
        self.raw.endpoints[ep].in_clusters[cluster].update_attribute(name,value)
    async def request(self,ep,cluster=None,**kwargs):
        cluster_id=cluster
        hdr,payload=foundation.ZCLHeader.deserialize(kwargs['data'])
        assert hdr.manufacturer is None
        self.calls.append((ep,cluster_id,hdr.command_id,payload))
        cluster=self.raw.endpoints[ep].in_clusters[cluster_id]
        if hdr.frame_control.is_general:
            data=ctypes.create_string_buffer(payload)
            scope=self.lib.gl_native_metadata_scope(cluster_id,int(hdr.command_id),data,len(payload))
            if self.replay_metadata and scope==1 and cluster_id in (12,13,15,16):
                self.bootstrap((ep,),split=True,clusters=(cluster_id,))
            schema=foundation.GENERAL_COMMANDS[hdr.command_id].schema
            request,rest=schema.deserialize(payload);assert not rest
            if hdr.command_id==foundation.GeneralCommand.Read_Attributes:
                if scope==2 and self.replay_metadata:self.bootstrap(tuple(range(1,7)),split=True,clusters=(12,13,15,16))
                records=[]
                for attr_id in request.attribute_ids:
                    definition=cluster.find_attribute(attr_id)
                    if self.fail_metadata_reads and cluster_id in (12,15,16) and definition.name!='present_value':
                        records.append(foundation.ReadAttributeRecord(attrid=attr_id,status=foundation.Status.FAILURE));continue
                    if definition.name not in self.values[(ep,cluster_id)]:
                        records.append(foundation.ReadAttributeRecord(attrid=attr_id,status=foundation.Status.UNSUPPORTED_ATTRIBUTE));continue
                    value=self.values[(ep,cluster_id)][definition.name]
                    records.append(foundation.ReadAttributeRecord(attrid=attr_id,status=foundation.Status.SUCCESS,
                        value=foundation.TypeValue(type=definition.zcl_type,value=definition.type(value))))
                return foundation.GENERAL_COMMANDS[foundation.GeneralCommand.Read_Attributes_rsp].schema(status_records=records)
            if hdr.command_id==foundation.GeneralCommand.Configure_Reporting:
                for record in request.config_records:
                    assert record.datatype==cluster.find_attribute(record.attrid).zcl_type
                    assert record.min_interval<=record.max_interval
                return foundation.GENERAL_COMMANDS[foundation.GeneralCommand.Configure_Reporting_rsp].schema(
                    status_records=[foundation.ConfigureReportingResponseRecord(status=foundation.Status.SUCCESS)])
            assert hdr.command_id==foundation.GeneralCommand.Write_Attributes
            assert len(request.attributes)==1
            op=Op();buf=ctypes.create_string_buffer(payload)
            status=self.lib.gl_native_write(ep,cluster_id,buf,len(payload),ctypes.byref(op))
            if self.fail:status=1
            if not status:
                attr=cluster.find_attribute(request.attributes[0].attrid)
                self.report(ep,cluster_id,attr.name,op.value)
            record=foundation.WriteAttributesStatusRecord(status=foundation.Status(status))
            if status:record.attrid=request.attributes[0].attrid
            return foundation.GENERAL_COMMANDS[foundation.GeneralCommand.Write_Attributes_rsp].schema(status_records=[record])
        raise AssertionError("Only standard global attribute commands are supported")
@pytest.fixture
def device(native):
    app=MagicMock();app.get_sequence.return_value=17
    raw=zigpy.device.Device(app,t.EUI64.convert('00:11:22:33:44:55:66:77'),0x1234)
    raw.manufacturer=SPEC['manufacturer'];raw.model=SPEC['model']
    raw.node_desc=NodeDescriptor(logical_type=2,complex_descriptor_available=0,user_descriptor_available=0,reserved=0,
        aps_flags=0,frequency_band=8,mac_capability_flags=0x80,manufacturer_code=0x1234,maximum_buffer_size=82,
        maximum_incoming_transfer_size=82,server_mask=0,maximum_outgoing_transfer_size=82,descriptor_capability_field=0)
    fw=Firmware(native);fw.raw=raw
    for num,entry in SPEC['endpoints'].items():
        ep=raw.add_endpoint(int(num));ep.profile_id=SPEC['profile'];ep.device_type=entry['device_type']
        for cluster_id,values in entry['clusters'].items():
            cid=int(cluster_id);cluster=ep.add_input_cluster(cid)
            fw.values[(int(num),cid)]={key:(float('nan') if value is None else value) for key,value in values.items()}
            if cid==0:fw.values[(int(num),cid)].update(manufacturer=SPEC['manufacturer'],model=SPEC['model'])
            for key,value in fw.values[(int(num),cid)].items():cluster.update_attribute(key,value)
        async def request(_num=int(num),**kwargs):return await fw.request(_num,**kwargs)
        ep.request=AsyncMock(side_effect=request)
    gateway=MagicMock();gateway.config.config.device_options.consider_unavailable_battery=21600
    gateway.config.config.device_options.consider_unavailable_mains=7200
    zha=Device(raw,gateway)
    entities=list(zha.discover_entities())
    for e in entities:e.recompute_capabilities()
    entities=[e for e in entities if e.is_supported() and e.is_supported_in_list(entities)]
    return raw,fw,entities

def named(entities,name):
    return next(e for e in entities if getattr(e,'name',None)==name or getattr(e,'_attr_fallback_name',None)==name)

@pytest.mark.parametrize('cluster,command,payload,scope',[
    (0,0,b'\x00\x00\x07\x00\xfd\xff',0), # health/capability probes
    (0,0,b'\x04\x00\x05\x00',2),          # identity interview
    (0,0,b'\x00\x00\x05\x00',2),          # mixed identity request
    (0,0,b'\x00\x40',1),                  # software build only
    (0,0,b'\x01\x00\x03\x00\x06\x00',1),
    (13,0,b'\x55\x00',0),                 # interval state only
    (12,0,b'\x55\x00\x6f\x00',0),         # sensor state/status only
    (16,0,b'\x55\x00',0),                 # switch state only
    (13,0,b'\x55\x00\x45\x00',1),         # mixed capability/state
    (13,0,b'\x00\x01',1),                 # number icon/application metadata
    (15,0,b'\x1c\x00',1),                 # binary description
    (13,6,b'\x00\x55\x00\x39',1),         # SDK validates configuration body
    (16,6,b'\x00\x55\x00\x10',1),
    (0,6,b'\x00',0),
    (13,2,b'\x55\x00\x39\x00\x00\x70\x42',0), # writes never replay
    (6,0,b'\x00\x00',0),
    (0,0,b'',0),
    (0,0,b'\x04',0),                       # truncated identity ID
    (0,10,b'\x04\x00',0),                 # report is not a read
])
def test_actual_metadata_filter(native,cluster,command,payload,scope):
    data=ctypes.create_string_buffer(payload)
    assert native.gl_native_metadata_scope(cluster,command,data,len(payload))==scope

@pytest.mark.asyncio
async def test_health_and_state_reads_reply_without_metadata_replay(device):
    raw,fw,_=device
    fw.values[(1,0)]['zcl_version']=3
    fw.values[(1,0)]['manufacturer']=SPEC['manufacturer']
    fw.values[(1,0)]['model']=SPEC['model']
    fw.bootstrap_calls.clear()
    values,failures=await raw.endpoints[1].in_clusters[0].read_attributes(['zcl_version'],allow_cache=False)
    assert values['zcl_version']==3 and not failures
    values,failures=await raw.endpoints[1].in_clusters[13].read_attributes(['present_value'],allow_cache=False)
    assert values['present_value']==60 and not failures
    assert not fw.bootstrap_calls
    await raw.endpoints[1].in_clusters[13].read_attributes(['max_present_value'],allow_cache=False)
    assert fw.bootstrap_calls==[((1,),(13,))]
    fw.bootstrap_calls.clear()
    await raw.endpoints[1].in_clusters[0].read_attributes(['manufacturer','model'],allow_cache=False)
    assert fw.bootstrap_calls==[(tuple(range(1,7)),(12,13,15,16))]

def test_quirk_free_discovery_metadata_unknowns(device):
    raw,fw,entities=device
    assert type(raw) is zigpy.device.Device
    assert all(type(c).__module__.startswith('zigpy.') for num,ep in raw.endpoints.items() if num for c in ep.in_clusters.values())
    assert named(entities,'Automatic spraying').is_on is True
    assert 6 not in raw.endpoints[1].in_clusters
    interval=named(entities,'Spray interval')
    assert interval.native_min_value==1 and interval.native_max_value==1440 and interval.native_step==1
    assert interval.native_unit_of_measurement=='min' and interval.native_value==60
    assert interval.icon=='mdi:timer'
    assert named(entities,'Sprays per can').icon=='mdi:counter'
    assert named(entities,'MCU supply voltage').native_unit_of_measurement=='V'
    assert named(entities,'Can remaining (est.)').native_unit_of_measurement=='%'
    assert named(entities,'Can remaining (est.)').native_value is None
    assert named(entities,'Estimated lifetime sprays').native_value==1
    assert named(entities,'Time since estimated spray').native_value==0
    assert named(entities,'Time since estimated spray').native_unit_of_measurement=='min'
    fw.report(6,12,'present_value',math.nan)
    assert named(entities,'Time since estimated spray').native_value is None
    assert named(entities,'Can registered').state.is_on is False
    assert len([e for e in entities if e.PLATFORM.value=='number'])==2
    assert len([e for e in entities if e.PLATFORM.value=='switch'])==3
    assert len([e for e in entities if e.PLATFORM.value=='binary_sensor'])==3

@pytest.mark.asyncio
async def test_native_controls_and_rejected_writes(device):
    raw,fw,entities=device
    automatic=named(entities,'Automatic spraying')
    assert automatic._cluster.cluster_id==16
    await automatic.async_turn_off();assert not fw.values[(1,16)]['present_value']
    await automatic.async_turn_on();assert fw.values[(1,16)]['present_value']
    interval=named(entities,'Spray interval')
    await interval.async_set_native_value(36);assert fw.values[(1,13)]['present_value']==36
    with pytest.raises(Exception):await interval.async_set_native_value(36.5)
    assert interval.native_value==36
    fw.fail=True
    with pytest.raises(Exception):await interval.async_set_native_value(90)
    assert fw.values[(1,13)]['present_value']==36
    fw.fail=False
    await named(entities,'Sprays per can').async_set_native_value(3000)
    assert fw.values[(2,13)]['present_value']==3000
    manual=named(entities,'Manual spray');await manual.async_turn_on()
    assert fw.values[(2,16)]['present_value']==1
    fw.report(2,16,'present_value',False);assert not manual.is_on
    reset=named(entities,'New can installed');await reset.async_turn_on()
    assert reset.is_on
    await reset.async_turn_off();assert not reset.is_on
    await reset.async_turn_on();assert reset.is_on
    fw.report(3,16,'present_value',False);assert not reset.is_on
    fw.report(4,12,'present_value',100);assert named(entities,'Can remaining (est.)').native_value==100
    fw.report(6,12,'present_value',30);assert named(entities,'Time since estimated spray').native_value==30

def test_contract_matches_firmware_and_new_key():
    source=(ROOT/'src/zigbee/zigbee_device.c').read_text()
    assert re.search(r'"'+SPEC['model']+r'",\s*15',source)
    for n,entry in SPEC['endpoints'].items():
        declaration=re.search(r'clusters'+n+r'\[\]\s*=\s*\{(.*?)\};',source,re.S).group(1)
        assert [int(x) for x in re.findall(r'CL\((\d+),',declaration)]==[int(x) for x in entry['clusters']]
        for cid,values in entry['clusters'].items():
            if 'description' in values:assert '"'+values['description']+'"' in source
    store=(ROOT/'src/app/settings_store.c').read_text()
    assert '"glade/interval-v1"' in store and 'strcmp(name, "interval-v1")' in store
    assert 'GL_RECORD_V1' not in store


@pytest.mark.asyncio
async def test_first_interview_reads_metadata_without_cached_quirk(device):
    raw,fw,_=device
    for ep_id,ep in raw.endpoints.items():
        if ep_id:
            for cluster in ep.in_clusters.values():cluster._attr_cache.clear()
    gateway=MagicMock();gateway.config.config.device_options.consider_unavailable_battery=21600
    gateway.config.config.device_options.consider_unavailable_mains=7200
    # Actual identity interview precedes ZHA discovery; firmware emits standard reports.
    await raw.endpoints[1].in_clusters[0].read_attributes(['manufacturer','model'],allow_cache=False)
    zha=Device(raw,gateway)
    await zha.async_initialize(False)
    entities=list(zha.platform_entities.values())
    assert named(entities,'Spray interval').native_value==60
    assert named(entities,'Can remaining (est.)').native_value is None
    assert named(entities,'MCU supply voltage').native_unit_of_measurement=='V'
    assert named(entities,'Automatic spraying').is_on is True
    assert named(entities,'Manual spray').is_on is False
    battery=next(e for e in entities if getattr(e, '_attribute_name', None)=='battery_percentage_remaining')
    assert battery.native_value is None
    assert any(cmd==foundation.GeneralCommand.Read_Attributes for ep,cid,cmd,p in fw.calls)
    await zha.on_remove()


@pytest.mark.asyncio
async def test_native_binding_and_reporting_configuration(device):
    raw,fw,_=device
    for ep_id,ep in raw.endpoints.items():
        if ep_id:
            for cluster in ep.in_clusters.values():cluster.bind=AsyncMock(return_value=[0])
    gateway=MagicMock();gateway.config.config.device_options.consider_unavailable_battery=21600
    gateway.config.config.device_options.consider_unavailable_mains=7200
    zha=Device(raw,gateway)
    await zha.async_configure()
    configs=[(ep,cid) for ep,cid,cmd,p in fw.calls if cmd==foundation.GeneralCommand.Configure_Reporting]
    assert len(configs)==15
    assert (1,1) in configs
    assert (1,16) in configs and (1,13) in configs and (2,13) in configs
    assert (2,16) in configs and (3,16) in configs
    await zha.on_remove()


def test_native_battery_unknown_and_reporting(device):
    raw,fw,entities=device
    battery=next(e for e in entities if getattr(e, '_attribute_name', None)=='battery_percentage_remaining')
    assert battery.native_value is None
    assert battery.state.battery_size=='AA' and battery.state.battery_quantity==2
    fw.report(1,1,'battery_voltage',21)
    fw.report(1,1,'battery_percentage_remaining',11)
    assert battery.native_value==5.5 and battery.state.battery_voltage==2.1
    fw.report(1,1,'battery_percentage_remaining',200)
    assert battery.native_value==100
    fw.report(1,1,'battery_percentage_remaining',255)
    assert battery.native_value is None


@pytest.mark.asyncio
@pytest.mark.parametrize('replay',[False,True])
async def test_number_metadata_after_reconfigure_without_basic_interview(device,replay):
    raw,fw,_=device
    # Re-interview/reconfigure can reuse identity while replacing attribute caches.
    for ep in (1,2):raw.endpoints[ep].in_clusters[13]._attr_cache.clear()
    fw.replay_metadata=replay
    for ep_id,ep in raw.endpoints.items():
        if ep_id:
            for cluster in ep.in_clusters.values():cluster.bind=AsyncMock(return_value=[0])
    gateway=MagicMock();gateway.config.config.device_options.consider_unavailable_battery=21600
    gateway.config.config.device_options.consider_unavailable_mains=7200
    zha=Device(raw,gateway)
    await zha.async_configure()
    await zha.async_initialize(False)
    numbers=[e for e in zha.platform_entities.values() if e.PLATFORM.value=='number']
    assert len(numbers)==2
    if replay:
        interval=named(numbers,'Spray interval');capacity=named(numbers,'Sprays per can')
        assert interval.native_value==60 and interval.native_max_value==1440
        assert interval.native_step==1 and interval.native_unit_of_measurement=='min'
        assert capacity.native_value==2400 and capacity.native_max_value==100000
        assert capacity.native_step==1
        assert interval.icon=='mdi:timer' and capacity.icon=='mdi:counter'
    else:
        assert all(e.fallback_name is None and e.native_max_value==1023 for e in numbers)
    await zha.on_remove()


@pytest.mark.asyncio
@pytest.mark.parametrize('replay',[False,True])
async def test_native_discovery_recovers_missing_switch_and_sensor_metadata(device,replay):
    raw,fw,_=device
    fw.replay_metadata=replay
    fw.fail_metadata_reads=True
    for ep in range(1,7):
        for cid,cluster in raw.endpoints[ep].in_clusters.items():
            cluster.bind=AsyncMock(return_value=[0])
            if cid in (12,15,16):
                cluster._attr_cache.clear()
                if 'present_value' in fw.values[(ep,cid)]:
                    cluster.update_attribute('present_value',fw.values[(ep,cid)]['present_value'])
    gateway=MagicMock();gateway.config.config.device_options.consider_unavailable_battery=21600
    gateway.config.config.device_options.consider_unavailable_mains=7200
    zha=Device(raw,gateway)
    await zha.async_configure()
    await zha.async_initialize(False)
    entities=list(zha.platform_entities.values())
    switches=[e for e in entities if e.PLATFORM.value=='switch']
    analog=[e for e in entities if type(e).__name__=='AnalogInputSensor']
    if replay:
        assert len(switches)==3 and len(analog)==6
        assert named(switches,'Automatic spraying').is_on
        assert not named(switches,'Manual spray').is_on
        assert not named(switches,'New can installed').is_on
        await named(switches,'Automatic spraying').async_turn_off()
        assert not fw.values[(1,16)]['present_value']
        assert named(analog,'MCU supply voltage').native_unit_of_measurement=='V'
        assert named(analog,'Can remaining (est.)').native_unit_of_measurement=='%'
    else:
        assert not switches and not analog
    await zha.on_remove()
