#include <iostream>
#include <iomanip>
#include <cmath>
#include "controller.h"

using namespace std;

int main(int argc, char* argv[]) {
    if (argc < 11) {
        cerr << "Hata: 10 adet arguman girilmelidir." << endl;
        return 1;
    }

    double cp = stod(argv[1]), ci = stod(argv[2]), cd = stod(argv[3]);
    double sp = stod(argv[4]), si = stod(argv[5]), sd = stod(argv[6]);
    double hp = stod(argv[7]), hi = stod(argv[8]), hd = stod(argv[9]);
    double target_freq = stod(argv[10]);

    control::Controller ctl;
    ctl.camera.set_gains(cp, ci, cd);
    ctl.speed.set_gains(sp, si, sd);
    ctl.heading.set_gains(hp, hi, hd); 

    // Python'un okuyacağı CSV başlıkları
    cout << "time,theta_target,cx,w,pan_deg,wheel_l,wheel_r\n";

    double dt = 0.033; // 30 Hz
    double time = 0.0;
    
    // Simülasyonu 10 saniyeye (300 adım) sabitledik
    for (int i = 0; i < 300; ++i) { 
        time += dt;
        control::ControlInput in;
        in.visible = true;
        
        // 1. FİZİKSEL ÇEVRİM: Hedef gercekte +-30 derece saga sola kaciyor
        double theta_target = 30.0 * sin(time * target_freq);
        
        // Kamera hedefe döndükçe, ikisi arasındaki açı hatası azalır
        double angle_error = theta_target - ctl.camera.pan();
        
        // Hata azaldıkça hedef kameranın merkezine (320px) yaklaşır. (FOV 60, Genişlik 640px)
        in.cx = 320.0 + (angle_error * (640.0 / 60.0)); 
        
        // 2. MESAFE ÇEVRİMİ: Hedef yavaşça bize yaklaşıyor (w_ref = 400px'de durmalı)
        in.w = 100.0 + (time * 30.0);
        
        // Engeller yok
        in.tof_left_mm = 2000.0;
        in.tof_front_mm = 2000.0;
        in.tof_right_mm = 2000.0;
        
        control::ControlOutput out = ctl.step(in, dt);
        
        cout << fixed << setprecision(3)
             << time << "," << theta_target << "," << *in.cx << "," << *in.w << ","
             << out.pan_deg << "," << out.wheel_l << "," << out.wheel_r << "\n";
    }
    return 0;
}
