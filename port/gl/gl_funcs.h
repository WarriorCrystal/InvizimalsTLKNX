/* Every GL entry point the layer calls: F(type suffix, name). */
#define GL_FUNCS(F) \
 F(ACTIVETEXTURE, ActiveTexture) F(ATTACHSHADER, AttachShader) F(BINDBUFFER, BindBuffer) F(BINDBUFFERRANGE, BindBufferRange) \
 F(BINDFRAMEBUFFER, BindFramebuffer) F(BINDSAMPLER, BindSampler) F(BINDTEXTURE, BindTexture) F(BINDVERTEXARRAY, BindVertexArray) \
 F(BINDVERTEXBUFFER, BindVertexBuffer) F(BLENDCOLOR, BlendColor) F(BLENDEQUATIONSEPARATEI, BlendEquationSeparatei) \
 F(BLENDFUNCSEPARATEI, BlendFuncSeparatei) F(BLITFRAMEBUFFER, BlitFramebuffer) F(BUFFERSTORAGE, BufferStorage) \
 F(CHECKFRAMEBUFFERSTATUS, CheckFramebufferStatus) F(CLEARBUFFERFI, ClearBufferfi) F(CLEARBUFFERFV, ClearBufferfv) F(CLEARBUFFERIV, ClearBufferiv) \
 F(CLIENTWAITSYNC, ClientWaitSync) F(CLIPCONTROL, ClipControl) F(COLORMASKI, ColorMaski) F(COMPILESHADER, CompileShader) \
 F(COMPRESSEDTEXSUBIMAGE2D, CompressedTexSubImage2D) F(COMPRESSEDTEXSUBIMAGE3D, CompressedTexSubImage3D) F(COPYIMAGESUBDATA, CopyImageSubData) \
 F(CREATEPROGRAM, CreateProgram) F(CREATESHADER, CreateShader) F(CULLFACE, CullFace) F(DEBUGMESSAGECALLBACK, DebugMessageCallback) \
 F(DELETEBUFFERS, DeleteBuffers) F(DELETEFRAMEBUFFERS, DeleteFramebuffers) F(DELETESAMPLERS, DeleteSamplers) F(DELETESYNC, DeleteSync) \
 F(DELETETEXTURES, DeleteTextures) F(DELETEVERTEXARRAYS, DeleteVertexArrays) F(DEPTHFUNC, DepthFunc) F(DEPTHMASK, DepthMask) \
 F(DEPTHRANGEF, DepthRangef) F(DISABLE, Disable) F(DISABLEI, Disablei) F(DRAWARRAYS, DrawArrays) F(DRAWBUFFERS, DrawBuffers) \
 F(DRAWELEMENTSBASEVERTEX, DrawElementsBaseVertex) F(DRAWARRAYSINSTANCEDBASEINSTANCE, DrawArraysInstancedBaseInstance) \
 F(DRAWELEMENTSINSTANCEDBASEVERTEXBASEINSTANCE, DrawElementsInstancedBaseVertexBaseInstance) F(VERTEXBINDINGDIVISOR, VertexBindingDivisor) F(ENABLE, Enable) F(ENABLEI, Enablei) F(ENABLEVERTEXATTRIBARRAY, EnableVertexAttribArray) \
 F(FENCESYNC, FenceSync) F(FINISH, Finish) F(FLUSH, Flush) F(FRAMEBUFFERTEXTURE2D, FramebufferTexture2D) F(FRONTFACE, FrontFace) \
 F(GENBUFFERS, GenBuffers) F(GENFRAMEBUFFERS, GenFramebuffers) F(GENSAMPLERS, GenSamplers) F(GENTEXTURES, GenTextures) \
 F(GENVERTEXARRAYS, GenVertexArrays) F(GETERROR, GetError) F(GETINTEGERV, GetIntegerv) F(GETPROGRAMINFOLOG, GetProgramInfoLog) F(GETPROGRAMIV, GetProgramiv) F(GETPROGRAMBINARY, GetProgramBinary) F(PROGRAMBINARY, ProgramBinary) \
 F(GETSHADERINFOLOG, GetShaderInfoLog) F(GETSHADERIV, GetShaderiv) F(GETSTRING, GetString) F(LINKPROGRAM, LinkProgram) \
 F(MAPBUFFERRANGE, MapBufferRange) F(PIXELSTOREI, PixelStorei) F(POLYGONOFFSET, PolygonOffset) F(POLYGONMODE, PolygonMode) F(READBUFFER, ReadBuffer) \
 F(READPIXELS, ReadPixels) F(SAMPLERPARAMETERF, SamplerParameterf) F(SAMPLERPARAMETERFV, SamplerParameterfv) F(SAMPLERPARAMETERI, SamplerParameteri) \
 F(SCISSOR, Scissor) F(SHADERSOURCE, ShaderSource) F(STENCILFUNCSEPARATE, StencilFuncSeparate) F(STENCILMASK, StencilMask) \
 F(STENCILOPSEPARATE, StencilOpSeparate) F(TEXBUFFERRANGE, TexBufferRange) F(TEXPARAMETERI, TexParameteri) F(TEXPARAMETERIV, TexParameteriv) \
 F(TEXSTORAGE2D, TexStorage2D) F(TEXSUBIMAGE2D, TexSubImage2D) F(TEXSUBIMAGE3D, TexSubImage3D) F(TEXTUREVIEW, TextureView) \
 F(USEPROGRAM, UseProgram) F(VERTEXATTRIBBINDING, VertexAttribBinding) F(VERTEXATTRIBFORMAT, VertexAttribFormat) F(VIEWPORT, Viewport) \
 F(DELETESHADER, DeleteShader) F(DELETEPROGRAM, DeleteProgram)
