"""Minimal WAV reader (PCM16/24/32 + float32) -> float array (frames, ch). numpy only."""
import struct, numpy as np
def read(p):
    b=open(p,'rb').read(); i=12; fmt=None
    while i < len(b):
        cid=b[i:i+4]; sz=struct.unpack('<I',b[i+4:i+8])[0]; body=b[i+8:i+8+sz]
        if cid==b'fmt ': tag,ch,sr=struct.unpack('<HHI',body[:8]); bits=struct.unpack('<H',body[14:16])[0]; tag = struct.unpack('<H',body[24:26])[0] if tag==0xFFFE else tag; fmt=(tag,ch,sr,bits)
        if cid==b'data':
            tag,ch,sr,bits=fmt
            if tag==3: x=np.frombuffer(body,'<f4')
            elif bits==16: x=np.frombuffer(body,'<i2')/32768.0
            elif bits==32: x=np.frombuffer(body,'<i4')/2147483648.0
            elif bits==24:
                u=np.frombuffer(body,np.uint8).reshape(-1,3).astype(np.int32); x=((u[:,0]|u[:,1]<<8|u[:,2]<<16)<<8>>8)/8388608.0
            return x[:len(x)//ch*ch].reshape(-1,ch).astype(np.float64), sr
        i+=8+sz+(sz&1)
    raise ValueError('no data chunk')
