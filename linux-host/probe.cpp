#include "options.hpp"
#include "video_sender.hpp"
#include "tls_client_transport.hpp"
#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <gst/gst.h>
#include <unistd.h>
#include <csignal>
#include <iostream>
#include <string>
#include <algorithm>
#include <mutex>

constexpr auto service="org.freedesktop.portal.Desktop";
constexpr auto desktop="/org/freedesktop/portal/desktop";
constexpr auto screen="org.freedesktop.portal.ScreenCast";
constexpr auto virtual_caps="video/x-raw,width=(int)2000,height=(int)1200,max-framerate=(fraction)60/1";
struct Error {
    GError* ptr=nullptr;
    ~Error(){ g_clear_error(&ptr); }
    void check(){ if(ptr) throw Failure(5,ptr->message); }
};
struct Variant {
    GVariant* p=nullptr;
    ~Variant(){ if(p) g_variant_unref(p); }
    Variant(const Variant&)=delete;
    explicit Variant(GVariant* v=nullptr):p(v){}
};
struct Portal {
    GDBusConnection* bus=nullptr;
    std::string request, session, prefix;
    guint response_sub=0, close_sub=0;
    GVariant* response=nullptr;
    bool closed=false;
    unsigned serial=0;
    void close(const std::string& path,const char* iface) {
        if(path.empty()) return;
        Error err;
        Variant reply(g_dbus_connection_call_sync(bus,service,path.c_str(),iface,"Close",nullptr,
            G_VARIANT_TYPE_UNIT,G_DBUS_CALL_FLAGS_NONE,2000,nullptr,&err.ptr));
        if(err.ptr) std::cerr<<"Close: "<<err.ptr->message<<"\n";
    }
    ~Portal(){
        if(response_sub) g_dbus_connection_signal_unsubscribe(bus,response_sub);
        if(close_sub) g_dbus_connection_signal_unsubscribe(bus,close_sub);
        close(request,"org.freedesktop.portal.Request");
        if(!closed) close(session,"org.freedesktop.portal.Session");
        if(response) g_variant_unref(response);
        if(bus) g_object_unref(bus);
    }
    void connect(){
        Error e;
        bus=g_bus_get_sync(G_BUS_TYPE_SESSION,nullptr,&e.ptr); e.check();
        prefix=g_dbus_connection_get_unique_name(bus)+1;
        std::replace(prefix.begin(),prefix.end(),'.','_');
    }
    void poll(){
        while(g_main_context_iteration(nullptr,FALSE)) {}
        if(h264::interrupted) throw Failure(130,"interrupted");
        if(closed || g_dbus_connection_is_closed(bus)) throw Failure(5,"session or bus closed");
    }
    GVariant* call(const char* iface,const char* method,GVariant* args,const GVariantType* type){
        Error e;
        auto r=g_dbus_connection_call_sync(bus,service,desktop,iface,method,args,type,
            G_DBUS_CALL_FLAGS_NONE,5000,nullptr,&e.ptr); e.check(); return r;
    }
    unsigned property(const char* name){
        Variant result(call("org.freedesktop.DBus.Properties","Get",g_variant_new("(ss)",screen,name),G_VARIANT_TYPE("(v)")));
        GVariant* raw; g_variant_get(result.p,"(v)",&raw); Variant value(raw);
        if(!g_variant_is_of_type(raw,G_VARIANT_TYPE_UINT32)) throw Failure(5,"invalid portal property");
        return g_variant_get_uint32(raw);
    }
    GVariant* ask(const char* method){
        poll();
        auto token="p"+std::to_string(++serial);
        request=std::string(desktop)+"/request/"+prefix+"/"+token;
        response_sub=g_dbus_connection_signal_subscribe(bus,service,"org.freedesktop.portal.Request","Response",
            request.c_str(),nullptr,G_DBUS_SIGNAL_FLAGS_NONE,
            [](GDBusConnection*,const gchar*,const gchar*,const gchar*,const gchar*,GVariant* v,gpointer data){
                auto& self=*static_cast<Portal*>(data);
                if(!self.response) self.response=g_variant_ref(v);
            },this,nullptr);
        GVariantBuilder b;
        g_variant_builder_init(&b,G_VARIANT_TYPE_VARDICT);
        g_variant_builder_add(&b,"{sv}","handle_token",g_variant_new_string(token.c_str()));
        GVariant* args;
        if(std::string_view(method)=="CreateSession"){
            g_variant_builder_add(&b,"{sv}","session_handle_token",g_variant_new_string("probe"));
            args=g_variant_new("(a{sv})",&b);
        } else if(std::string_view(method)=="SelectSources"){
            g_variant_builder_add(&b,"{sv}","types",g_variant_new_uint32(source));
            if(embed_cursor)
                g_variant_builder_add(&b,"{sv}","cursor_mode",g_variant_new_uint32(embedded_cursor_mode));
            args=g_variant_new("(oa{sv})",session.c_str(),&b);
        } else args=g_variant_new("(osa{sv})",session.c_str(),"",&b);
        Variant ack(call(screen,method,args,G_VARIANT_TYPE("(o)")));
        const char* path; g_variant_get(ack.p,"(&o)",&path);
        if(request!=path){ request=path; throw Failure(5,"unexpected portal request path"); }
        auto limit=g_get_monotonic_time()+120*G_TIME_SPAN_SECOND;
        while(!response){
            poll();
            if(g_get_monotonic_time()>limit) throw Failure(5,"portal response timed out");
            g_usleep(10000);
        }
        request.clear();
        g_dbus_connection_signal_unsubscribe(bus,response_sub); response_sub=0;
        Variant packet(response); response=nullptr;
        if(!g_variant_is_of_type(packet.p,G_VARIANT_TYPE("(ua{sv})"))) throw Failure(5,"invalid portal response");
        guint code; GVariant* dict;
        g_variant_get(packet.p,"(u@a{sv})",&code,&dict);
        Variant owned(dict); check_response(code);
        return g_variant_ref(dict);
    }
    unsigned source=0;
    bool embed_cursor=false;
    guint start(){
        Variant created(ask("CreateSession"));
        const char* path=nullptr;
        if(!g_variant_lookup(created.p,"session_handle","&s",&path) || !g_variant_is_object_path(path))
            throw Failure(5,"missing session handle");
        session=path;
        close_sub=g_dbus_connection_signal_subscribe(bus,service,"org.freedesktop.portal.Session","Closed",
            session.c_str(),nullptr,G_DBUS_SIGNAL_FLAGS_NONE,
            [](GDBusConnection*,const gchar*,const gchar*,const gchar*,const gchar*,GVariant*,gpointer d){
                static_cast<Portal*>(d)->closed=true;
            },this,nullptr);
        Variant selected(ask("SelectSources"));
        Variant started(ask("Start"));
        Variant streams(g_variant_lookup_value(started.p,"streams",G_VARIANT_TYPE("a(ua{sv})")));
        if(!streams.p || g_variant_n_children(streams.p)!=1) throw Failure(5,"expected one stream");
        Variant stream(g_variant_get_child_value(streams.p,0));
        guint node; g_variant_get_child(stream.p,0,"u",&node); return node;
    }
    int remote(){
        Error e; GUnixFDList* fds=nullptr;
        Variant reply(g_dbus_connection_call_with_unix_fd_list_sync(bus,service,desktop,screen,"OpenPipeWireRemote",
            g_variant_new("(o@a{sv})",session.c_str(),g_variant_new_array(G_VARIANT_TYPE("{sv}"),nullptr,0)),
            G_VARIANT_TYPE("(h)"),G_DBUS_CALL_FLAGS_NONE,5000,nullptr,&fds,nullptr,&e.ptr));
        e.check(); gint index; g_variant_get(reply.p,"(h)",&index);
        if(!fds) throw Failure(5,"missing remote fd");
        int fd=g_unix_fd_list_get(fds,index,&e.ptr); g_object_unref(fds); e.check(); return fd;
    }
};
struct Capture {
    int fd;
    GstElement* pipeline=nullptr;
    GstBus* bus=nullptr;
    GstCaps* last_caps=nullptr;
    std::mutex lock;
    gint64 first=0, deadline=0;
    guint64 frames=0;
    int width=0,height=0,seconds;
    bool stable_dimensions=true;
    Capture(int remote,int duration):fd(remote),seconds(duration){}
    ~Capture(){
        if(pipeline) {
            gst_element_set_state(pipeline,GST_STATE_NULL);
            gst_object_unref(pipeline);
        }
        if(bus) gst_object_unref(bus);
        if(last_caps) gst_caps_unref(last_caps);
        ::close(fd);
    }
    static void handoff(GstElement*,GstBuffer*,GstPad* pad,gpointer data){
        auto& c=*static_cast<Capture*>(data);
        auto now=g_get_monotonic_time();
        std::lock_guard<std::mutex> guard(c.lock);
        if(c.deadline && now>=c.deadline) return;
        GstCaps* caps=gst_pad_get_current_caps(pad);
        if(!caps) return;
        auto s=gst_caps_get_structure(caps,0);
        int w=0,h=0;
        auto fmt=gst_structure_get_string(s,"format");
        if(fmt && gst_structure_get_int(s,"width",&w) && gst_structure_get_int(s,"height",&h)){
            if(!c.frames){
                c.first=now; c.deadline=now+c.seconds*G_TIME_SPAN_SECOND;
            } else if(w!=c.width || h!=c.height) c.stable_dimensions=false;
            if(!c.last_caps || !gst_caps_is_equal(c.last_caps,caps)){
                gst_caps_replace(&c.last_caps,caps);
                auto description=gst_caps_to_string(caps);
                std::cout<<"Negotiated stream caps "<<description<<std::endl;
                g_free(description);
            }
            c.width=w; c.height=h; ++c.frames;
        }
        gst_caps_unref(caps);
    }
    void run(Portal& portal,guint node,bool request_mode){
        pipeline=gst_pipeline_new("probe");
        auto src=gst_element_factory_make("pipewiresrc",nullptr);
        if(!src) throw Failure(5,"install gstreamer1.0-pipewire");
        gst_bin_add(GST_BIN(pipeline),src);
        auto sink=gst_element_factory_make("fakesink",nullptr);
        if(!sink) throw Failure(5,"missing fakesink");
        gst_bin_add(GST_BIN(pipeline),sink);
        g_object_set(src,"fd",fd,"path",std::to_string(node).c_str(),nullptr);
        g_object_set(sink,"signal-handoffs",TRUE,"sync",FALSE,"enable-last-sample",FALSE,nullptr);
        g_signal_connect(sink,"handoff",G_CALLBACK(handoff),this);
        const auto requested_caps=request_mode ? virtual_caps : "video/x-raw";
        std::cout<<"Requested stream caps "<<requested_caps<<std::endl;
        auto caps=gst_caps_from_string(requested_caps);
        auto linked=gst_element_link_filtered(src,sink,caps);
        gst_caps_unref(caps);
        if(!linked) throw Failure(5,"cannot link raw capture");
        bus=gst_element_get_bus(pipeline);
        if(gst_element_set_state(pipeline,GST_STATE_PLAYING)==GST_STATE_CHANGE_FAILURE)
            throw Failure(5,"cannot start capture pipeline");
        auto timeout=g_get_monotonic_time()+20*G_TIME_SPAN_SECOND;
        for(;;){
            portal.poll();
            auto msg=gst_bus_timed_pop_filtered(bus,20*GST_MSECOND,
                static_cast<GstMessageType>(GST_MESSAGE_ERROR|GST_MESSAGE_EOS));
            if(msg){
                Error err;
                if(GST_MESSAGE_TYPE(msg)==GST_MESSAGE_ERROR) gst_message_parse_error(msg,&err.ptr,nullptr);
                gst_message_unref(msg); err.check(); throw Failure(5,"unexpected end of stream");
            }
            std::lock_guard<std::mutex> guard(lock);
            auto now=g_get_monotonic_time();
            if(!frames && now>=timeout) throw Failure(5,"no negotiated raw frames within 20 seconds");
            if(frames && now>=deadline) break;
        }
        std::lock_guard<std::mutex> guard(lock);
        double fps=double(frames)/seconds;
        std::cout<<"Last negotiated pixels "<<width<<"x"<<height
                 <<"\nFrames "<<frames<<" in "<<seconds<<" s, average "<<fps<<" fps"
                 <<"\nStable 2000x1200: "<<(stable_dimensions && width==2000 && height==1200 ? "yes":"no")
                 <<"\nMeasured average >=60 fps: "<<(fps>=60 ? "yes":"no")<<"\n";
    }
    void record(Portal& portal,guint node,const char* path);
    void stream(Portal& portal,guint node,const Options& options,video::Transport& transport, const video::Connection* usb = nullptr);
    void encode(Portal& portal,guint node,h264::Pipeline& encoder,h264::Counts& counts,
                const std::function<void()>& check_transport = {});
};

namespace {
const std::string portal_encoder_prefix = std::string("pipewiresrc name=source ! ") + virtual_caps +
    " ! identity name=captured ! videoconvert ! "
    "videorate name=rate skip-to-first=true max-closing-segment-duplication-duration=0 ! " +
    h264::raw_mode + ",format=NV12 ! ";

std::string stream_queue(StreamQueue mode) {
    const auto profile = stream_queue_profile(mode,g_getenv("HOST_PROBE_RAW_QUEUE"));
    if (profile == "baseline") return h264::encode_queue;
    if (profile == "reduced") return "queue max-size-buffers=2 max-size-bytes=0 max-size-time=0 leaky=no";
    if (profile == "leaky") return "queue max-size-buffers=2 max-size-bytes=0 max-size-time=0 leaky=downstream";
    throw Failure(2,"HOST_PROBE_RAW_QUEUE must be baseline, reduced, or leaky");
}

std::string test_encoder_delay() {
    const char* env = g_getenv("HOST_PROBE_TEST_DELAY_US");
    if (!env) return {};
    const std::string_view text(env);
    unsigned delay = 0;
    const auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(),end,delay);
    if (result.ec != std::errc{} || result.ptr != end || delay > 100000)
        throw Failure(2,"HOST_PROBE_TEST_DELAY_US must be an integer from 0 to 100000");
    return delay ? "identity sleep-time=" + std::to_string(delay) + " ! " : "";
}

void close_capture(Portal& portal) {
    portal.close(portal.session,"org.freedesktop.portal.Session");
    portal.session.clear();
}
}

void Capture::encode(Portal& portal,guint node,h264::Pipeline& encoder,h264::Counts& counts,
                     const std::function<void()>& check_transport){
    h264::Stats captured;
    guint64 duplicates=0,dropped=0;
    // The pipeline must be stopped before returning, including when a callback fails.
    try {
        auto source=encoder.find("source");
        auto rate=encoder.find("rate");
        g_object_set(source.get(),"fd",fd,"path",std::to_string(node).c_str(),nullptr);
        h264::configure_encoder(encoder,counts);
        encoder.count("captured",captured);
        std::cout<<"Requested stream caps "<<virtual_caps
                 <<"\nEncoder input: NV12 2000x1200@60, 20000 kbps CBR"<<std::endl;
        auto start=g_get_monotonic_time();
        gint64 eos_sent=0;
        bool announced=false;
        encoder.run("Capture/encode",seconds*h264::fps,[&](GstElement* element){
            portal.poll();
            if(check_transport) check_transport();
            auto now=g_get_monotonic_time();
            auto first=captured.first.load();
            if(!first && now-start>=20*G_TIME_SPAN_SECOND)
                throw Failure(5,"no captured frames within 20 seconds");
            if(first && !announced){
                auto* pad=gst_element_get_static_pad(GST_ELEMENT(source.get()),"src");
                auto* caps=gst_pad_get_current_caps(pad);
                gst_object_unref(pad);
                if(caps){
                    auto* description=gst_caps_to_string(caps);
                    std::cout<<"Negotiated stream caps "<<description<<std::endl;
                    g_free(description);
                    gst_caps_unref(caps);
                    announced=true;
                }
            }
            if(seconds && first && !eos_sent && now-first>=seconds*G_TIME_SPAN_SECOND){
                eos_sent=now;
                if(!gst_element_send_event(element,gst_event_new_eos()))
                    throw Failure(5,"could not send end of stream");
            }
            if(eos_sent && now-eos_sent>=10*G_TIME_SPAN_SECOND)
                throw Failure(5,"encoder did not drain within 10 seconds");
        });
        if(!eos_sent) throw Failure(5,"capture ended before the requested interval");
        g_object_get(rate.get(),"duplicate",&duplicates,"drop",&dropped,nullptr);
        auto wall=(eos_sent-captured.first.load())/double(G_TIME_SPAN_SECOND);
        std::cout<<"Capture window "<<wall<<" s, portal delivery "<<captured.frames/wall<<" fps"
                 <<", encoded "<<counts.encoded.frames/wall<<" fps over capture window\n";
        gst_element_set_state(encoder.element(),GST_STATE_NULL);
    } catch(...) {
        gst_element_set_state(encoder.element(),GST_STATE_NULL);
        std::cout<<"Portal frames "<<captured.frames<<", corrupt "<<captured.corrupted<<'\n';
        throw;
    }
    std::cout<<"Portal frames "<<captured.frames<<", videorate duplicated "<<duplicates
             <<", dropped "<<dropped<<'\n';
    if(!counts.input.frames || captured.corrupted || counts.input.corrupted ||
       counts.encoded.corrupted || counts.input.frames!=counts.encoded.frames)
        throw Failure(5,"empty capture or mismatched or corrupt encoded frames");
}

void Capture::record(Portal& portal,guint node,const char* path){
    h264::Output output(path);
    h264::Counts counts;
    try {
        {
            h264::Pipeline encoder(portal_encoder_prefix + "identity name=input ! " + h264::encode_tail);
            std::cout<<"Encode queue: "<<h264::encode_queue<<std::endl;
            g_object_set(encoder.find("output").get(),"fd",output.fd,nullptr);
            encode(portal,node,encoder,counts);
        }
        close_capture(portal);
        struct stat info {};
        if(fstat(output.fd,&info)!=0 || info.st_size<=0)
            throw Failure(5,"could not measure H.264 output");
        std::cout<<"Output "<<info.st_size<<" bytes, "
                 <<info.st_size*8.0*h264::fps/counts.encoded.frames/1000000<<" Mbps over stream duration\n";
        h264::decode(output,counts.encoded.frames,counts);
        if(counts.encoded.frames!=counts.decoded.frames || counts.decoded.corrupted)
            throw Failure(5,"frame count or corruption check failed");
        if(h264::interrupted) throw Failure(130,"interrupted");
        output.publish();
    } catch(...) {
        counts.report();
        throw;
    }
    counts.report();
    std::cout<<"PASS: verified 2000x1200@60 H.264 saved to "<<path<<'\n';
}

void Capture::stream(Portal& portal,guint node,const Options& options,video::Transport& transport, const video::Connection* usb){
    auto queue=stream_queue(options.stream_queue);
    auto delay=test_encoder_delay();

    video::StreamTiming timing;
    video::Sender sender(transport,timing);
    h264::Counts counts;
    try {
        {
            std::cout<<"Raw stream queue: "<<queue<<std::endl;
            if(!delay.empty()) std::cout<<"Test stage after raw queue: "<<delay<<std::endl;
            h264::Pipeline encoder(portal_encoder_prefix + queue + " name=encode_queue ! " +
                delay + "identity name=input ! " + h264::va_encoder +
                " b-frames=0 ! h264parse config-interval=-1 ! " + h264::au_caps +
                " ! identity name=encoded ! "
                "appsink name=transport emit-signals=true sync=false max-buffers=2 drop=false");
            sender.attach(encoder);
            timing.attach(encoder);
            encode(portal,node,encoder,counts,[&]{ if (usb) usb->check(); else transport.check(); });
        }
        close_capture(portal);
        if(counts.encoded.frames!=sender.sent) throw Failure(5,"TCP sent frame count mismatch");
        if(timing.raw_inputs()!=counts.input.frames+timing.raw_drops())
            std::cerr<<"Raw queue timing accounting mismatch after drain\n";
        counts.decoded.frames=sender.finish();
        counts.report();
        std::cout<<"PASS: receiver confirmed "<<sender.sent<<" frames at 2000x1200@60, "
                 <<sender.bytes<<" H.264 bytes, "
                 <<sender.bytes*8.0*h264::fps/sender.sent/1000000<<" Mbps over stream duration\n";
    } catch(...) {
        timing.report();
        counts.report();
        std::cout<<"TCP access units sent before failure: "<<sender.sent<<'\n';
        throw;
    }
    timing.report();
}

int main(int argc,char** argv){
    if(argc==2 && std::string_view(argv[1])=="--help"){
        std::cout<<usage<<'\n';
        return 0;
    }
    try {
        auto o=parse(argc,argv);
        const auto port=o.stream_port ? receiver::parse_port(o.stream_port) : 0;
        std::signal(SIGPIPE,SIG_IGN);
        std::signal(SIGINT,h264::interrupt); std::signal(SIGTERM,h264::interrupt);
        gst_init(nullptr,nullptr);
        video::Object<GSocket> lan(nullptr, g_object_unref);
        std::unique_ptr<video::TlsClientTransport> tls;
        if (o.lan_socket >= 0) {
            GError* error = nullptr;
            lan.reset(g_socket_new_from_fd(o.lan_socket, &error));
            if (!lan) throw tether::dbus_error(error);
            g_socket_set_blocking(lan.get(), FALSE);
            const auto tablet = "/proc/self/fd/" + std::to_string(o.tablet_cert);
            const auto host = "/proc/self/fd/" + std::to_string(o.host_identity);
            tls = std::make_unique<video::TlsClientTransport>(lan.get(), tablet.c_str(), host.c_str(), host.c_str());
            close(o.tablet_cert);
            close(o.host_identity);
            std::cout << "Authenticated LAN receiver" << std::endl;
        }
        Portal portal; portal.connect(); portal.source=o.type;
        auto version=portal.property("version"), types=portal.property("AvailableSourceTypes");
        std::cout<<"ScreenCast v"<<version<<", source mask "<<types<<" (1 monitor, 2 window, 4 virtual)"<<std::endl;
        if(!(types&o.type)) throw Failure(4,"selected source unavailable");
        if(version>=2){
            try {
                auto modes=portal.property("AvailableCursorModes");
                portal.embed_cursor=supports_embedded_cursor(modes);
                std::cout<<"Portal cursor mask "<<modes<<std::endl;
            } catch(const Failure& e){
                std::cerr<<"Could not query portal cursor modes: "<<e.what()<<'\n';
            }
        }
        std::cout<<"Portal cursor: "<<(portal.embed_cursor
            ? "requesting embedded (cursor_mode=2)" : "using portal default")<<std::endl;
        auto node=portal.start();
        std::cout<<"PipeWire node "<<node<< (o.seconds ? ", measuring " + std::to_string(o.seconds) + " seconds from first frame" : ", continuous streaming")<<std::endl;
        Capture capture(portal.remote(),o.seconds);
        if (tls) {
            tls->write("V", 1, g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND);
            capture.stream(portal,node,o,*tls);
        } else if (o.stream_port) {
            auto connection = video::connect_receiver(o.stream_interface, o.stream_address, port);
            capture.stream(portal,node,o,connection.transport,&connection);
        }
        else if(o.output) capture.record(portal,node,o.output);
        else capture.run(portal,node,o.request_mode);
        return 0;
    } catch(const Failure& e){ std::cerr<<e.what()<<"\n"; return e.code; }
      catch(const std::invalid_argument& e){ std::cerr<<e.what()<<"\n"; return 2; }
      catch(const std::exception& e){ std::cerr<<e.what()<<"\n"; return h264::interrupted ? 130 : 5; }
}
