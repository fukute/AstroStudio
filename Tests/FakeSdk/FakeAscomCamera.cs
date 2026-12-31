// A stand-in ASCOM camera driver for the tests of camera/AscomCom.cpp on Windows (CI): a .NET class called over COM, as most
// ASCOM drivers are. A colour camera of 320 x 200 with named gains. Pixels: 1000 + x + y. install_fake_ascom.ps1 registers it.
using System;
using System.Collections;
using System.Runtime.InteropServices;
using System.Threading;

[assembly: ComVisible(false)]

namespace AstroFake
{
    [ComVisible(true), Guid("6D0F0C52-3A57-4C0B-9A0C-5C1C2A7D3E11"), ProgId("AstroFake.Camera"), ClassInterface(ClassInterfaceType.AutoDispatch)]
    public class Camera
    {
        bool connected, cooler;
        short gain, bin = 1;
        double target;
        int numX = 320, numY = 200, startX, startY;
        DateTime done = DateTime.MaxValue;
        bool exposing;

        void Check()
        {
            if (Thread.CurrentThread.GetApartmentState() != ApartmentState.STA) throw new InvalidOperationException("not an STA");
            if (!connected) throw new COMException("not connected", unchecked((int)0x80040407));
        }
        static Exception Missing(string what) { return new COMException(what + " is not implemented", unchecked((int)0x80040400)); }

        public bool Connected { get { return connected; } set { connected = value; } }
        public string Name { get { return "Fake ASCOM Camera"; } }
        public string Description { get { return "a camera for tests"; } }
        public short InterfaceVersion { get { return 3; } }
        public int CameraXSize { get { Check(); return 320; } }
        public int CameraYSize { get { Check(); return 200; } }
        public double PixelSizeX { get { Check(); return 3.76; } }
        public double PixelSizeY { get { Check(); return 3.76; } }
        public int MaxADU { get { Check(); return 65535; } }
        public int SensorType { get { Check(); return 2; } }
        public short BayerOffsetX { get { Check(); return 0; } }
        public short BayerOffsetY { get { Check(); return 0; } }
        public double ExposureMin { get { Check(); return 0.001; } }
        public double ExposureMax { get { Check(); return 3600; } }
        public short MaxBinX { get { Check(); return 2; } }
        public short MaxBinY { get { Check(); return 2; } }
        public short BinX { get { Check(); return bin; } set { Check(); bin = value; } }
        public short BinY { get { Check(); return bin; } set { Check(); if (value != bin) throw new COMException("BinY"); } }
        public int NumX { get { return numX; } set { Check(); numX = value; } }
        public int NumY { get { return numY; } set { Check(); numY = value; } }
        public int StartX { get { return startX; } set { Check(); startX = value; } }
        public int StartY { get { return startY; } set { Check(); startY = value; } }
        public ArrayList Gains { get { Check(); return new ArrayList { "Low", "Middle", "High" }; } }
        public short Gain
        {
            get { Check(); return gain; }
            set { Check(); if (value < 0 || value > 2) throw new COMException("gain " + value + " is out of range", unchecked((int)0x80040401)); gain = value; }
        }
        public short GainMin { get { throw Missing("GainMin"); } }
        public short GainMax { get { throw Missing("GainMax"); } }
        public int Offset { get { throw Missing("Offset"); } set { throw Missing("Offset"); } }
        public ArrayList ReadoutModes { get { Check(); return new ArrayList { "Normal" }; } }
        public short ReadoutMode { get { return 0; } set { } }
        public bool CanSetCCDTemperature { get { Check(); return true; } }
        public bool CanGetCoolerPower { get { Check(); return false; } }
        public bool CanAbortExposure { get { Check(); return true; } }
        public bool CanStopExposure { get { Check(); return false; } }
        public bool CoolerOn { get { Check(); return cooler; } set { Check(); cooler = value; } }
        public double SetCCDTemperature { get { Check(); return target; } set { Check(); target = value; } }
        public double CCDTemperature { get { Check(); return cooler ? target : 20.5; } }
        public int CameraState { get { Check(); return exposing ? 2 : 0; } }
        public bool ImageReady { get { Check(); if (exposing && DateTime.Now >= done) exposing = false; return !exposing && done != DateTime.MaxValue; } }
        public void StartExposure(double duration, bool light)
        {
            Check();
            if (exposing) throw new COMException("already exposing");
            if (numX * bin > 320 || numY * bin > 200 || startX != 0 || startY != 0) throw new COMException("the area");
            exposing = true;
            done = DateTime.Now.AddSeconds(duration);
        }
        public void AbortExposure() { Check(); exposing = false; done = DateTime.MaxValue; }
        public object ImageArray
        {
            get
            {
                Check();
                var a = new int[numX, numY];
                for (int x = 0; x < numX; ++x)
                    for (int y = 0; y < numY; ++y) a[x, y] = 1000 + x + y;
                return a;
            }
        }
        public void SetupDialog() { }
    }
}
