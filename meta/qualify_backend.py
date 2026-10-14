#!/usr/bin/env python3
"""Private-server execution and measured stereo output for real Linux backends."""
import argparse
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import time


def require_owned(path,root):
    path=Path(path).resolve();root=Path(root).resolve()
    if path==root or not path.is_relative_to(root):raise ValueError('endpoint must be within owned test directory')
    return path


def measure(raw,rate,gain):
    if len(raw)%8 or len(raw)<rate//4*8:raise ValueError('missing or short stereo capture')
    samples=list(struct.iter_unpack('<ff',raw));frames=len(samples)
    if any(not math.isfinite(v) for frame in samples for v in frame):raise ValueError('nonfinite capture')
    amplitudes=[];residuals=[]
    for channel,(frequency,input_amplitude) in enumerate([(440,.125),(880,.0625)]):
        expected=input_amplitude*gain
        cosine=sum(frame[channel]*math.cos(2*math.pi*frequency*i/rate) for i,frame in enumerate(samples))*2/frames
        sine=sum(frame[channel]*math.sin(2*math.pi*frequency*i/rate) for i,frame in enumerate(samples))*2/frames
        amplitude=math.hypot(cosine,sine);amplitudes.append(amplitude)
        residual=math.sqrt(sum((frame[channel]-cosine*math.cos(2*math.pi*frequency*i/rate)-sine*math.sin(2*math.pi*frequency*i/rate))**2 for i,frame in enumerate(samples))/frames);residuals.append(residual)
        if abs(amplitude-expected)>expected*.015 or residual>expected*.02:
            raise ValueError(f'channel {channel}: amplitude {amplitude}, expected {expected}, residual {residual}')
    return dict(frames=frames,rate=rate,gain=gain,amplitudes=amplitudes,residuals=residuals)

def capture_measurement(path,rate,gain,after_bytes,timeout=5):
    start=time.monotonic();attempts=[];span=rate//2*8
    while time.monotonic()-start<timeout:
        size=path.stat().st_size
        if size//8*8>=after_bytes+span:
            with path.open('rb') as f:f.seek(size//8*8-span);window=f.read(span)
            try:
                result=measure(window,rate,gain)
                result.update(settle_seconds=time.monotonic()-start,capture_end_bytes=size,attempts=attempts)
                return result,window
            except ValueError as ex:
                attempts.append(dict(elapsed=time.monotonic()-start,error=str(ex),capture_bytes=size))
                if 'nonfinite' in str(ex):raise
        time.sleep(.1)
    raise ValueError('no fresh stable capture within bound: '+json.dumps(attempts[-3:]))


def require_quantum(top,node_id,expected):
    observed=[]
    for line in top.splitlines():
        fields=line.split()
        if len(fields)>=4 and fields[1]==str(node_id) and fields[2].isdigit():
            observed.append(int(fields[2]))
    if not observed or observed[-1]!=expected:
        raise ValueError(f'effective quantum for node {node_id}: {observed}, expected {expected}')
    return observed[-1]

class Session:
    def __init__(self,output,backend):
        self.output=output;self.backend=backend;self.processes=[];self.commands=[]
        self.private=output/'private';self.private.mkdir(mode=0o700)
        runtime=self.private/'runtime';runtime.mkdir(mode=0o700)
        self.env={**os.environ,'XDG_RUNTIME_DIR':str(runtime),'XDG_CONFIG_HOME':str(self.private/'config'),
          'XDG_CACHE_HOME':str(self.private/'cache'),'XDG_STATE_HOME':str(self.private/'state'),
          'PULSE_RUNTIME_PATH':str(runtime),'PULSE_SERVER':'unix:'+str(runtime/'pulse'),
          'PIPEWIRE_RUNTIME_DIR':str(runtime),'PIPEWIRE_REMOTE':'jdsp-validation','PULSE_SINK':'jdsp_validation_output',
          'DBUS_SESSION_BUS_ADDRESS':'unix:path='+str(runtime/'bus'),
          'DBUS_SYSTEM_BUS_ADDRESS':'unix:path='+str(runtime/'bus'),
          'QT_QPA_PLATFORM':'offscreen','JDSP_VALIDATION_PRIVATE':'1',
          'ASAN_OPTIONS':'detect_leaks=1:abort_on_error=1','UBSAN_OPTIONS':'halt_on_error=1:print_stacktrace=1'}
        # Backend-specific overrides outrank XDG settings. Never inherit host configs.
        for key in ['PIPEWIRE_CONFIG_DIR','PIPEWIRE_CONFIG_NAME','PIPEWIRE_CONFIG_PREFIX',
                    'PIPEWIRE_MODULE_DIR','PIPEWIRE_SPA_PLUGIN_DIR','PIPEWIRE_PROPS',
                    'PULSE_CLIENTCONFIG','PULSE_COOKIE','WIREPLUMBER_CONFIG_DIR',
                    'WIREPLUMBER_DATA_DIR','WIREPLUMBER_MODULE_DIR']:
            self.env.pop(key,None)
        for path in [runtime,runtime/'pulse',runtime/'jdsp-validation',runtime/'bus']:
            require_owned(path,self.private)
            if len(str(path).encode())>=104:raise ValueError('private socket path too long; use a shorter output directory')
    def run(self,argv,expected=0):
        n=len(self.commands);r=subprocess.run(argv,env=self.env,capture_output=True,timeout=15)
        (self.output/f'command-{n}.stdout').write_bytes(r.stdout);(self.output/f'command-{n}.stderr').write_bytes(r.stderr)
        self.commands.append(dict(argv=list(map(str,argv)),exit_code=r.returncode,expected=expected))
        if any(marker in (r.stdout+r.stderr).decode(errors='replace') for marker in ['ERROR: AddressSanitizer','ERROR: LeakSanitizer','runtime error:']):raise ValueError('command sanitizer report')
        if r.returncode!=expected:raise ValueError('command failed: '+str(argv)+' '+r.stderr.decode(errors='replace'))
        return r.stdout.decode(errors='replace')
    def start(self,name,argv,stdin=None,stdout=None):
        log=(self.output/(name+'.stdout')).open('wb') if stdout is None else stdout
        err=(self.output/(name+'.stderr')).open('wb')
        p=subprocess.Popen(argv,env=self.env,stdin=stdin,stdout=log,stderr=err)
        self.processes.append((name,p));self.commands.append(dict(argv=list(map(str,argv)),pid=p.pid,stdout=name+'.stdout',stderr=name+'.stderr'))
        return p
    def wait(self,predicate,timeout=10):
        start=time.monotonic()
        while not predicate():
            if time.monotonic()-start>timeout:raise ValueError('readiness/event timeout')
            time.sleep(.05)
    def event(self,name,command=None):
        result=[]
        def ready():
            for line in (self.output/'driver.stdout').read_text(errors='replace').splitlines():
                if line.startswith('JDSP_EVENT '):
                    value=json.loads(line[11:])
                    if value.get('event')==name and (command is None or value.get('command')==command):result.append(value);return True
            return False
        self.wait(ready);return result[-1]
    def send(self,driver,command):
        driver.stdin.write((command+'\n').encode());driver.stdin.flush()
    def servers(self,rate):
        runtime=Path(self.env['XDG_RUNTIME_DIR'])
        self.start('dbus',['dbus-daemon','--session','--nofork','--address='+self.env['DBUS_SESSION_BUS_ADDRESS']]);self.wait(lambda:(runtime/'bus').exists())
        if self.backend=='pulseaudio':
            config=self.private/'pulse.pa';config.write_text(f'load-module module-native-protocol-unix socket={runtime}/pulse auth-anonymous=1\nload-module module-null-sink sink_name=jdsp_validation_output rate={rate} channels=2 format=float32le\nset-default-sink jdsp_validation_output\n')
            self.start('server',['pulseaudio','-n','-F',str(config),'--daemonize=no','--use-pid-file=no','--exit-idle-time=-1','--log-target=stderr']);self.wait(lambda:(runtime/'pulse').exists())
            self.run(['pactl','info']);sinks=self.run(['pactl','list','short','sinks'])
            if 'jdsp_validation_output' not in sinks or 'RDPSink' in sinks:raise ValueError('wrong PulseAudio server')
        else:
            config=self.private/'pipewire.conf';source=Path('/usr/share/pipewire/pipewire.conf').read_text().replace('core.name   = pipewire-0','core.name   = jdsp-validation')
            source=source.replace('context.objects = [','''context.objects = [
 { factory = adapter args = {
   factory.name = support.null-audio-sink
   node.name = jdsp_validation_output
   node.description = "JDSP validation output"
   media.class = Audio/Sink
   audio.position = [ FL FR ]
   adapter.auto-port-config = { mode = dsp monitor = true position = preserve }
 } }
''',1);source=source.replace('#default.clock.rate          = 48000',f'default.clock.rate = {rate}')
            config.write_text(source)
            self.start('server',['pipewire','-c',str(config)]);self.wait(lambda:(runtime/'jdsp-validation').exists())
            self.run(['pw-cli','info','0'])
            # Existing policy with hardware monitors explicitly disabled before enable-all.
            for profile,lines in [('main','alsa_monitor.enabled = false\nv4l2_monitor.enabled = false\nlibcamera_monitor.enabled = false\n'),('bluetooth','bluez_monitor.enabled = false\n')]:
                folder=self.private/'config/wireplumber'/(profile+'.lua.d');folder.mkdir(parents=True,exist_ok=True);(folder/'89-validation.lua').write_text(lines)
            self.start('policy',['wireplumber']);time.sleep(.5)
    def cleanup(self):
        for name,p in reversed(self.processes):
            if p.poll() is None:
                p.terminate()
                try:p.wait(timeout=5)
                except subprocess.TimeoutExpired:p.kill();p.wait();self.commands.append(dict(cleanup=name,forced=True))
            self.commands.append(dict(process=name,exit_code=p.returncode))


def qualify(binary,backend,output,rate=48000):
    output.mkdir(parents=True,exist_ok=False);session=Session(output,backend);report={'status':'running','backend':backend,'binary':str(binary),'rate':rate,'commands':session.commands,'stages':[],
      'linux_revision':subprocess.check_output(['git','rev-parse','HEAD'],cwd=Path(__file__).resolve().parents[1],text=True).strip(),
      'source_status':subprocess.check_output(['git','status','--porcelain'],cwd=Path(__file__).resolve().parents[1],text=True).strip(),
      'unexecuted':['physical-device listening','hardware/device switching','PulseAudio live rate switch','Android','ViPER','Windows']}
    try:
        session.servers(rate)
        valid=session.private/'valid.eel';invalid=session.private/'invalid.eel'
        valid.write_text('@init\ngain=.5;\n@slider\ncoefficient=gain;\n@block\nactive_gain=coefficient;\n@sample\nspl0*=active_gain;spl1*=active_gain;\n');invalid.write_text('@sample\nspl0=;\n')
        startup=session.run([str(binary),str(valid),str(invalid),'--startup-close'])
        if '"event":"startup_closed"' not in startup:raise ValueError('startup close completion missing')
        report['startup_close']='pass'
        driver=session.start('driver',[str(binary),str(valid),str(invalid)],stdin=subprocess.PIPE)
        session.event('ready');session.send(driver,'transport');completion=session.event('completion','transport')
        if completion['terminal']!=0:raise ValueError('valid source did not publish')
        # Raw deterministic input, no codec. Capture separate channels and frequencies.
        raw=session.private/'input.f32';period=b''.join(struct.pack('<ff',.125*math.sin(2*math.pi*440*i/rate),.0625*math.sin(2*math.pi*880*i/rate)) for i in range(rate))
        with raw.open('wb') as f:
            for _ in range(90):f.write(period)
        capture=output/'capture.f32';record=capture.open('wb')
        if backend=='pulseaudio':
            session.start('capture',['pacat','--record','--device=jdsp_validation_output.monitor',f'--rate={rate}','--channels=2','--format=float32le','--raw'],stdout=record)
            session.start('playback',['pacat','--playback','--device=JamesDSP',f'--rate={rate}','--channels=2','--format=float32le','--raw',str(raw)])
        else:
            session.start('capture',['pw-cat','--record','--target=jdsp_validation_output',f'--rate={rate}','--channels=2','--format=f32','-'],stdout=record)
            session.start('playback',['pw-cat','--playback','--target=jamesdsp_sink',f'--rate={rate}','--channels=2','--format=f32','-'],stdin=raw.open('rb'))
        monitor=output/'input-monitor.f32'
        if backend=='pulseaudio':
            session.start('input-monitor',['pacat','--record','--device=JamesDSP.monitor',f'--rate={rate}','--channels=2','--format=float32le','--raw'],stdout=monitor.open('wb'))
        else:
            session.start('input-monitor',['pw-cat','--record','--target=jamesdsp_sink',f'--rate={rate}','--channels=2','--format=f32','-'],stdout=monitor.open('wb'))
        time.sleep(2)
        if backend=='pipewire':
            session.run(['pw-dump']);session.run(['pw-link','-l'])
        else:
            session.run(['pactl','list','sink-inputs']);session.run(['pactl','list','source-outputs']);session.run(['pactl','list','sinks'])
        before=(output/'driver.stdout').read_bytes().count(b'JDSP_EVENT ')
        session.send(driver,'status')
        session.wait(lambda:(output/'driver.stdout').read_bytes().count(b'JDSP_EVENT ')>before)
        report['negotiated_backend']=json.loads(next(line[11:] for line in reversed((output/'driver.stdout').read_text(errors='replace').splitlines()) if line.startswith('JDSP_EVENT ')))
        for command,gain in [('transport',1),('bypass',1),('gain',.5),('invalid',.5),('freeze',1),('unfreeze',.5),('restart',.5)]:
            phase_position=capture.stat().st_size
            if not report['stages']:
                outcome=completion
            else:
                # Consume only the next matching completion, never an old same-command event.
                previous=(output/'driver.stdout').read_bytes().count(b'JDSP_EVENT ')
                session.send(driver,command)
                def next_event():return (output/'driver.stdout').read_bytes().count(b'JDSP_EVENT ')>previous
                session.wait(next_event)
                events=[json.loads(line[11:]) for line in (output/'driver.stdout').read_text(errors='replace').splitlines() if line.startswith('JDSP_EVENT ')]
                if command in ['gain','invalid','restart']:
                    def completed():
                        values=[json.loads(line[11:]) for line in (output/'driver.stdout').read_text(errors='replace').splitlines() if line.startswith('JDSP_EVENT ')]
                        return any(v.get('event')=='completion' and v.get('command')==command for v in values[previous:])
                    session.wait(completed)
                    events=[json.loads(line[11:]) for line in (output/'driver.stdout').read_text(errors='replace').splitlines() if line.startswith('JDSP_EVENT ')]
                outcome=next(v for v in reversed(events) if v.get('command')==command and (command not in ['gain','invalid','restart'] or v.get('event')=='completion'))
                if outcome.get('command')!=command:raise ValueError('uncorrelated stage outcome')
                expected=1 if command=='invalid' else 0
                if command in ['gain','invalid','restart'] and outcome.get('terminal')!=expected:raise ValueError('unexpected publication outcome')
            result,window=capture_measurement(capture,rate,gain,phase_position)
            (output/(str(len(report['stages']))+'-'+command+'.f32')).write_bytes(window);report['stages'].append(dict(command=command,outcome=outcome,measurement=result));print(backend,command,'measured',result['amplitudes'],flush=True)
        if backend=='pipewire':
            for key,value in [('clock.force-quantum',2048),('clock.force-quantum',512),('clock.force-rate',44100 if rate==48000 else 48000)]:
                phase_position=capture.stat().st_size
                session.run(['pw-metadata','-n','settings','0',key,str(value)])
                time.sleep(1)
                before=(output/'driver.stdout').read_bytes().count(b'JDSP_EVENT ')
                session.send(driver,'status')
                session.wait(lambda:(output/'driver.stdout').read_bytes().count(b'JDSP_EVENT ')>before)
                status=json.loads(next(line[11:] for line in reversed((output/'driver.stdout').read_text(errors='replace').splitlines()) if line.startswith('JDSP_EVENT ')))
                if key=='clock.force-rate' and status.get('rate')!=str(value):raise ValueError('rate change did not reach DSP backend')
                if key=='clock.force-quantum':
                    nodes=json.loads(session.run(['pw-dump']))
                    matches=[node['id'] for node in nodes if node.get('info',{}).get('props',{}).get('node.name')=='jdsp_validation_output']
                    if len(matches)!=1:raise ValueError('private graph driver not uniquely identified for quantum observation')
                    top=session.run(['pw-top','-b','-n','2'])
                    status['effective_quantum']=require_quantum(top,matches[0],value)
                    status['quantum_node_id']=matches[0]
                result,window=capture_measurement(capture,rate,.5,phase_position)
                name=key+'-'+str(value);(output/(name+'.f32')).write_bytes(window);report['stages'].append(dict(command=name,outcome=status,measurement=result))
                print(backend,name,'measured',result['amplitudes'],flush=True)
        session.send(driver,'quit');session.event('closed');driver.wait(timeout=15)
        if driver.returncode!=0:raise ValueError('backend did not exit cleanly')
        text=(output/'driver.stderr').read_text(errors='replace')+(output/'driver.stdout').read_text(errors='replace')
        if any(marker in text for marker in ['ERROR: AddressSanitizer','ERROR: LeakSanitizer','runtime error:']):raise ValueError('backend sanitizer report')
        if backend=='pulseaudio':
            remaining=session.run(['pactl','list','short','sinks'])
            if '\tJamesDSP\t' in remaining:raise ValueError('owned Pulse sink survived teardown')
        else:
            remaining=session.run(['pw-dump'])
            nodes=json.loads(remaining)
            if any(x.get('info',{}).get('props',{}).get('node.name')=='jamesdsp_sink' or str(x.get('info',{}).get('props',{}).get('node.name','')).startswith('jdsp_@PwJamesDspPlugin') for x in nodes):raise ValueError('owned PipeWire node survived teardown')
        session.run([str(binary),'--intentional-failure'],expected=1)
        report['status']='pass'
    except Exception as ex:report.update(status='fail',error=str(ex))
    finally:
        session.cleanup()
        if any(c.get('forced') for c in session.commands):report.update(status='fail',error='forced cleanup of an owned process')
        (output/'summary.json').write_text(json.dumps(report,indent=2)+'\n')
    return report


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--binary',type=Path,required=True);p.add_argument('--backend',choices=['pipewire','pulseaudio'],required=True);p.add_argument('--output',type=Path,required=True);p.add_argument('--rate',type=int,choices=[44100,48000],default=48000);a=p.parse_args()
    r=qualify(a.binary.resolve(),a.backend,a.output.resolve(),a.rate);print(r['status'],r.get('error',''));return int(r['status']!='pass')
if __name__=='__main__':sys.exit(main())
